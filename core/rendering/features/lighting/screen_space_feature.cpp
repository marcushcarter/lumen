#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <cstring>

namespace lumen {

static constexpr uint32_t FLAG_HISTORY = 1u << 0;
static constexpr uint32_t FLAG_REFLECTION = 1u << 1;
static constexpr const char* GUIDE_NAMES[2] = { "SS_Guide", "SS_GuidePrev" };
static constexpr const char* GI_HISTORY_NAMES[2] = { "SS_GiHistory", "SS_GiHistoryPrev" };
static constexpr const char* RF_HISTORY_NAMES[2] = { "SS_RfHistory", "SS_RfHistoryPrev" };
static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _half(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.5f;
    ci.height_scale = 0.5f;
    return ci;
}

static uint32_t _groups(int32_t p_count)
{
    return ((uint32_t)p_count + 7) / 8;
}

static int32_t _min_width(std::initializer_list<const drivers::DeviceDriverVulkan::Image*> p_images)
{
    uint32_t w = UINT32_MAX;
    for (const auto* img : p_images) w = std::min(w, img->extent.width);
    return (int32_t)w;
}

static int32_t _min_height(std::initializer_list<const drivers::DeviceDriverVulkan::Image*> p_images)
{
    uint32_t h = UINT32_MAX;
    for (const auto* img : p_images) h = std::min(h, img->extent.height);
    return (int32_t)h;
}

void ScreenSpaceFeature::_add_temporal(RenderGraph::Pass& r_pass, const char* p_name, const char* p_out, bool p_create, bool p_reflection)
{
    const char* sample_name = p_reflection ? "SS_RfSample" : "SS_GiSample";
    const char* prev_name = p_reflection ? RF_HISTORY_NAMES[1] : GI_HISTORY_NAMES[1];
    r_pass.name = p_reflection ? "SsRfTemporal" : "SsGiTemporal";
    r_pass.category = PASS_CATEGORY_GI;
    r_pass.setup = [sample_name, prev_name, p_out, p_create](RenderGraph::Builder& b) {
        if (p_create) b.create_image(p_out, _half(p_out));
        for (const char* name : { sample_name, GUIDE_NAMES[0], GUIDE_NAMES[1], prev_name, "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, p_out);
    };
    r_pass.execute = [this, sample_name, prev_name, p_out, p_name, p_reflection](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image(sample_name);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(GUIDE_NAMES[1]);
        auto* prev_history = cl.graph->image(prev_name);
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(p_out);
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_history || !motion || !out || !camera) return;
        const bool valid = (p_reflection ? rf_valid : gi_valid) && ctx->frame->hiz_history_valid;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t history_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{};
        pc.camera = camera->device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_history_index = prev_history->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.history_slot = out->bindless_storage;
        pc.flags = (valid ? FLAG_HISTORY : 0u) | (p_reflection ? FLAG_REFLECTION : 0u);
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.half_size[0] = _min_width({ sample, guide_img, out });
        pc.half_size[1] = _min_height({ sample, guide_img, out });
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch(p_name, _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        if (p_reflection) rf_written = true;
    };
}

void ScreenSpaceFeature::_add_filter(RenderGraph::Pass& r_pass, const char* p_pass, const char* p_name, const char* p_in, const char* p_out, bool p_create, uint32_t p_step, bool p_reflection)
{
    r_pass.name = p_pass;
    r_pass.category = PASS_CATEGORY_GI;
    r_pass.setup = [p_in, p_out, p_create](RenderGraph::Builder& b) {
        if (p_create) b.create_image(p_out, _half(p_out));
        _read_compute(b, p_in);
        _read_compute(b, GUIDE_NAMES[0]);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, p_out);
    };
    r_pass.execute = [this, p_in, p_out, p_name, p_step, p_reflection](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image(p_in);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* out = cl.graph->image(p_out);
        auto* camera = cl.graph->buffer("Camera");
        if (!in || !guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t history_index;
            uint32_t guide_index;
            uint32_t out_slot;
            uint32_t flags;
            uint32_t step;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, p_reflection ? FLAG_REFLECTION : 0u, p_step, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { _min_width({ in, guide_img, out }), _min_height({ in, guide_img, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch(p_name, _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        if (!p_reflection && std::strcmp(p_out, GI_HISTORY_NAMES[0]) == 0) gi_written = true;
    };
}

void ScreenSpaceFeature::_create_passes()
{
    guide_pass.name = "SsGuide";
    guide_pass.category = PASS_CATEGORY_GI;
    guide_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        if (b.graph->image_resource("G_Surface")) _read_compute(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, GUIDE_NAMES[0]);
    };
    guide_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* out = cl.graph->image(GUIDE_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, surface ? surface->bindless_sampled : UINT32_MAX, out->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { (int32_t)out->extent.width, (int32_t)out->extent.height } };
        cl.dd->command_bind_pipeline(cl.cmd, guide_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SS guide", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
        guide_written = true;
    };

    gi_trace_pass.name = "SsGiTrace";
    gi_trace_pass.category = PASS_CATEGORY_GI;
    gi_trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("SS_GiSample", _half("SS_GiSample"));
        for (const char* name : { GUIDE_NAMES[0], "G_Depth", "G_Motion", "SS_Bounce" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "SS_GiSample");
    };
    gi_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image("SS_Bounce");
        auto* out = cl.graph->image("SS_GiSample");
        auto* camera = cl.graph->buffer("Camera");
        if (!guide_img || !depth || !motion || !color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t guide_index;
            uint32_t depth_index;
            uint32_t color_index;
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, guide_img->bindless_sampled, depth->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, motion->bindless_sampled, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { _min_width({ guide_img, out }), _min_height({ guide_img, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, gi_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSGI trace", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
    };

    rf_trace_pass.name = "SsRfTrace";
    rf_trace_pass.category = PASS_CATEGORY_GI;
    rf_trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("SS_RfSample", _half("SS_RfSample"));
        for (const char* name : { GUIDE_NAMES[0], "G_Depth", "G_Surface", "G_Motion", "PrevSceneColor" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "SS_RfSample");
    };
    rf_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* depth = cl.graph->image("G_Depth");
        auto* surface = cl.graph->image("G_Surface");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image("PrevSceneColor");
        auto* out = cl.graph->image("SS_RfSample");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!guide_img || !depth || !surface || !motion || !color || !out || !camera || !light) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            uint32_t guide_index;
            uint32_t depth_index;
            uint32_t surface_index;
            uint32_t color_index;
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, light->device_address, guide_img->bindless_sampled, depth->bindless_sampled, surface->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, motion->bindless_sampled, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { _min_width({ guide_img, out }), _min_height({ guide_img, out }) } };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, rf_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SSR trace", _groups(pc.half_size[0]), _groups(pc.half_size[1]));
    };

    _add_temporal(gi_temporal_pass, "SSGI temporal", "SS_GiAccum", true, false);
    _add_filter(gi_filter_pass, "SsGiFilter1", "SSGI filter 1", "SS_GiAccum", GI_HISTORY_NAMES[0], false, 1, false);
    _add_filter(gi_filter2_pass, "SsGiFilter2", "SSGI filter 2", GI_HISTORY_NAMES[0], "SS_GiFilter", true, 2, false);
    _add_filter(gi_filter3_pass, "SsGiFilter3", "SSGI filter 3", "SS_GiFilter", "SS_GiFinal", true, 4, false);
    _add_temporal(rf_temporal_pass, "SSR temporal", RF_HISTORY_NAMES[0], false, true);
    _add_filter(rf_filter_pass, "SsRfFilter", "SSR filter", RF_HISTORY_NAMES[0], "SS_RfFinal", true, 1, true);

    capture_pass.name = "SsCapture";
    capture_pass.category = PASS_CATEGORY_GI;
    capture_pass.never_cull = true;
    capture_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "SceneColor");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "PrevSceneColor");
    };
    capture_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* color = cl.graph->image("SceneColor");
        auto* out = cl.graph->image("PrevSceneColor");
        auto* camera = cl.graph->buffer("Camera");
        if (!color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t color_index;
            uint32_t out_slot;
            int32_t size[2];
        } pc{ camera->device_address, color->bindless_sampled, out->bindless_storage, { _min_width({ color, out }), _min_height({ color, out }) } };
        cl.dd->command_bind_pipeline(cl.cmd, capture_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SS capture", _groups(pc.size[0]), _groups(pc.size[1]));
        captured = true;
    };
}

void ScreenSpaceFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    const bool half_ok = guide[0].image && guide[0].extent.width == w && guide[0].extent.height == h;
    const bool full_ok = prev_color.image && bounce.image && prev_color.extent.width == g.width && prev_color.extent.height == g.height;
    if (half_ok && full_ok) return;
    auto make = [&](drivers::DeviceDriverVulkan::Image& r_img, const char* p_name, uint32_t p_w, uint32_t p_h) {
        if (r_img.image) retired.emplace_back(g.epoch, std::move(r_img));
        r_img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = p_name;
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = p_w;
        ci.fixed_height = p_h;
        ci.pool = ctx->dd->image_persistent_pool;
        r_img = ctx->dd->image_create_dedicated(ci, { p_w, p_h });
    };
    if (!half_ok) {
        for (uint32_t i = 0; i < 2; i++) {
            make(guide[i], "ss_guide", w, h);
            make(gi_history[i], "ss_gi_history", w, h);
            make(rf_history[i], "ss_rf_history", w, h);
        }
        gi_written = gi_valid = rf_written = rf_valid = guide_written = false;
    }
    if (!full_ok) {
        make(prev_color, "ss_prev_color", g.width, g.height);
        make(bounce, "ss_bounce", g.width, g.height);
        captured = color_ready = false;
    }
}

void ScreenSpaceFeature::_collect(uint64_t p_epoch, bool p_all)
{
    for (size_t i = 0; i < retired.size();) {
        if (p_all || p_epoch >= retired[i].first + ctx->graph->frame_count) {
            ctx->dd->image_free(retired[i].second);
            retired[i] = std::move(retired.back());
            retired.pop_back();
        } else {
            ++i;
        }
    }
}

Error ScreenSpaceFeature::create_resources()
{
    _create_passes();
    return Error::OK;
}

Error ScreenSpaceFeature::create_pipelines()
{
    guide_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_GUIDE_COMP", "lighting/ss_guide.comp");
    gi_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_GI_TRACE_COMP", "lighting/ss_gi_trace.comp");
    rf_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_RF_TRACE_COMP", "lighting/ss_rf_trace.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_TEMPORAL_COMP", "lighting/ss_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_FILTER_COMP", "lighting/ss_filter.comp");
    capture_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_CAPTURE_COMP", "lighting/ss_capture.comp");
    return Error::OK;
}

void ScreenSpaceFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &guide_pipe, &gi_trace_pipe, &rf_trace_pipe, &temporal_pipe, &filter_pipe, &capture_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &guide[i], &gi_history[i], &rf_history[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    for (drivers::DeviceDriverVulkan::Image* img : { &prev_color, &bounce }) {
        if (img->image) ctx->dd->image_free(*img);
        *img = {};
    }
    gi_written = gi_valid = rf_written = rf_valid = guide_written = captured = color_ready = active = false;
}

void ScreenSpaceFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    const bool want_gi = gi_enabled;
    const bool want_rf = rf_enabled && g.image_resource("G_Surface");
    if (!f || !f->lit || (!want_gi && !want_rf) || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || g.width == 0 || g.height == 0) {
        gi_written = rf_written = guide_written = captured = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!guide[0].image || !gi_history[0].image || !rf_history[0].image || !prev_color.image || !bounce.image || !guide_pipe.pipeline || !gi_trace_pipe.pipeline || !rf_trace_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline || !capture_pipe.pipeline) {
        gi_written = rf_written = guide_written = captured = false;
        return;
    }

    const bool guide_valid = guide_written;
    gi_valid = gi_written && guide_valid && want_gi;
    rf_valid = rf_written && guide_valid && want_rf;
    gi_written = rf_written = guide_written = false;
    color_ready = captured;
    captured = false;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(GI_HISTORY_NAMES[i], &gi_history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(RF_HISTORY_NAMES[i], &rf_history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image("PrevSceneColor", &prev_color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.import_image("SS_Bounce", &bounce, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.add(&guide_pass);
    if (want_gi) {
        g.add(&gi_trace_pass);
        g.add(&gi_temporal_pass);
        g.add(&gi_filter_pass);
        g.add(&gi_filter2_pass);
        g.add(&gi_filter3_pass);
    }
    if (want_rf) {
        g.add(&rf_trace_pass);
        g.add(&rf_temporal_pass);
        g.add(&rf_filter_pass);
    }
}

void ScreenSpaceCaptureFeature::build(RenderGraph& g)
{
    if (!owner || !owner->active || !g.image_resource("SceneColor")) return;
    g.add(&owner->capture_pass);
}

}
