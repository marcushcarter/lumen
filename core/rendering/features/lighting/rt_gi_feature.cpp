#include <core/rendering/features/lighting/rt_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/resources/geometry_pool.h>
#include <algorithm>

namespace lumen {

static constexpr uint32_t TEMPORAL_HISTORY = 1u << 0;
static constexpr const char* SLOW_NAMES[2] = { "GI_RtAccum", "GI_RtAccumPrev" };
static constexpr const char* FAST_NAMES[2] = { "GI_RtFast", "GI_RtFastPrev" };
static constexpr const char* GUIDE_NAMES[2] = { "GI_RtGuide", "GI_RtGuidePrev" };
static constexpr const char* CASCADE_IMAGES[2] = { "SunCascade0", "SunCascade1" };
static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _quarter(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.25f;
    ci.height_scale = 0.25f;
    return ci;
}

static uint32_t _groups(int32_t p_count)
{
    return ((uint32_t)p_count + 7) / 8;
}

static void _read_scene(RenderGraph::Builder& b)
{
    b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    b.read_buffer("RtScene", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtSkinPositions")) b.read_buffer("RtSkinPositions", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtSkinNodes")) b.read_buffer("RtSkinNodes", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (b.graph->buffer_resource("RtTlas")) b.read_buffer("RtTlas", COMPUTE, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
        b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    }
}

static VkDeviceAddress _terrain(RenderGraph::CommandList& cl)
{
    auto* terrain = cl.graph->buffer("Terrain");
    return terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
}

void RtGiFeature::_create_passes()
{
    trace_pass.name = "RtGiTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtSample", _quarter("GI_RtSample"));
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Motion");
        _read_compute(b, "GI_RtGuidePrev");
        _read_compute(b, "GI_RtAccumPrev");
        _read_scene(b);
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_compute(b, name);
        }
        if (b.graph->buffer_resource("SunReceivers")) b.read_buffer("SunReceivers", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        _write_compute(b, "GI_RtGuide");
        _write_compute(b, "GI_RtSample");
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* prev_slow = cl.graph->image("GI_RtAccumPrev");
        auto* sample = cl.graph->image("GI_RtSample");
        auto* scene = cl.graph->buffer("RtScene");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        if (!depth || !normal || !motion || !guide_img || !prev_guide || !prev_slow || !sample || !scene || !camera || !light || !geometry) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? trace_hw_pipe : trace_sw_pipe;
        if (!pipe.pipeline) return;
        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress receivers;
            uint32_t cascade_index[2];
            uint32_t shadow_sampler_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t guide_slot;
            uint32_t sample_slot;
            uint32_t prev_guide_index;
            uint32_t prev_slow_index;
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t frame;
            uint32_t flags;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.terrain = _terrain(cl);
        auto* receivers = cl.graph->buffer("SunReceivers");
        pc.receivers = receivers ? receivers->device_address : 0;
        for (uint32_t c = 0; c < 2; c++) {
            auto* cascade = cl.graph->image(CASCADE_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.guide_slot = guide_img->bindless_storage;
        pc.sample_slot = sample->bindless_storage;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_slow_index = prev_slow->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.frame = frame;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)depth->extent.width;
        pc.full_size[1] = (int32_t)depth->extent.height;
        pc.quarter_size[0] = (int32_t)std::min(guide_img->extent.width, sample->extent.width);
        pc.quarter_size[1] = (int32_t)std::min(guide_img->extent.height, sample->extent.height);
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI trace", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
    };

    temporal_pass.name = "RtGiTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtTemporal", _quarter("GI_RtTemporal"));
        for (const char* name : { "GI_RtSample", "GI_RtGuide", "GI_RtGuidePrev", "GI_RtAccumPrev", "GI_RtFastPrev", "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtTemporal");
        _write_compute(b, "GI_RtFast");
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_RtSample");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* prev_guide = cl.graph->image("GI_RtGuidePrev");
        auto* prev_slow = cl.graph->image("GI_RtAccumPrev");
        auto* prev_fast = cl.graph->image("GI_RtFastPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* slow_out = cl.graph->image("GI_RtTemporal");
        auto* fast_out = cl.graph->image("GI_RtFast");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_slow || !prev_fast || !motion || !slow_out || !fast_out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_slow_index;
            uint32_t prev_fast_index;
            uint32_t motion_index;
            uint32_t slow_slot;
            uint32_t fast_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{};
        pc.camera = camera->device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_slow_index = prev_slow->bindless_sampled;
        pc.prev_fast_index = prev_fast->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.slow_slot = slow_out->bindless_storage;
        pc.fast_slot = fast_out->bindless_storage;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.quarter_size[0] = (int32_t)std::min(fast_out->extent.width, sample->extent.width);
        pc.quarter_size[1] = (int32_t)std::min(fast_out->extent.height, sample->extent.height);
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI temporal", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
    };

    clamp_pass.name = "RtGiClamp";
    clamp_pass.category = PASS_CATEGORY_GI;
    clamp_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_RtTemporal", "GI_RtFast", "GI_RtGuide" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtAccum");
    };
    clamp_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* slow_in = cl.graph->image("GI_RtTemporal");
        auto* fast_in = cl.graph->image("GI_RtFast");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* out = cl.graph->image("GI_RtAccum");
        auto* camera = cl.graph->buffer("Camera");
        if (!slow_in || !fast_in || !guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t slow_index;
            uint32_t fast_index;
            uint32_t guide_index;
            uint32_t out_slot;
            int32_t full_size[2];
            int32_t quarter_size[2];
        } pc{ camera->device_address, slow_in->bindless_sampled, fast_in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min(out->extent.width, slow_in->extent.width), (int32_t)std::min(out->extent.height, slow_in->extent.height) } };
        cl.dd->command_bind_pipeline(cl.cmd, clamp_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI clamp", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
        written = true;
    };

    filter_pass.name = "RtGiFilter";
    filter_pass.category = PASS_CATEGORY_GI;
    filter_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_RtFinal", _quarter("GI_RtFinal"));
        _read_compute(b, "GI_RtAccum");
        _read_compute(b, "GI_RtGuide");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_RtFinal");
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image("GI_RtAccum");
        auto* guide_img = cl.graph->image("GI_RtGuide");
        auto* out = cl.graph->image("GI_RtFinal");
        auto* camera = cl.graph->buffer("Camera");
        if (!in || !guide_img || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t in_index;
            uint32_t guide_index;
            uint32_t out_slot;
            int32_t quarter_size[2];
            int32_t full_size[2];
        } pc{ camera->device_address, in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, { (int32_t)std::min(out->extent.width, in->extent.width), (int32_t)std::min(out->extent.height, in->extent.height) }, { (int32_t)cl.graph->width, (int32_t)cl.graph->height } };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT GI filter", _groups(pc.quarter_size[0]), _groups(pc.quarter_size[1]));
    };
}

void RtGiFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 3) / 4;
    const uint32_t h = (g.height + 3) / 4;
    if (slow[0].image && slow[0].extent.width == w && slow[0].extent.height == h) return;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i] }) {
            if (img->image) retired.emplace_back(g.epoch, std::move(*img));
            *img = {};
        }
    }
    written = valid = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i] }) {
            drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
            ci.name = img == &slow[i] ? "rt_gi_slow" : (img == &fast[i] ? "rt_gi_fast" : "rt_gi_guide");
            ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
            ci.fixed_width = w;
            ci.fixed_height = h;
            ci.pool = ctx->dd->image_persistent_pool;
            *img = ctx->dd->image_create_dedicated(ci, { w, h });
        }
    }
}

void RtGiFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error RtGiFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_ci.compare = true;
    sampler_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_ci.name = "rt_gi_shadow";
    shadow_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    _create_passes();
    return Error::OK;
}

Error RtGiFeature::create_pipelines()
{
    trace_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_SW_COMP", "raytracing/rt_gi_trace_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) trace_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TRACE_HW_COMP", "raytracing/rt_gi_trace_hw.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_TEMPORAL_COMP", "raytracing/rt_gi_temporal.comp");
    clamp_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_CLAMP_COMP", "raytracing/rt_gi_clamp.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_GI_FILTER_COMP", "raytracing/rt_gi_filter.comp");
    return Error::OK;
}

void RtGiFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &trace_sw_pipe, &trace_hw_pipe, &temporal_pipe, &clamp_pipe, &filter_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(shadow_sampler);
    shadow_sampler = {};
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &slow[i], &fast[i], &guide[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    written = valid = false;
}

void RtGiFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !ctx->ray_tracing || !ctx->geometry || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || g.width == 0 || g.height == 0) {
        written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!slow[0].image || !fast[0].image || !guide[0].image || !ctx->ray_tracing->ensure(*f, g)) {
        written = false;
        return;
    }

    valid = written;
    written = false;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(SLOW_NAMES[i], &slow[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(FAST_NAMES[i], &fast[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.add(&trace_pass);
    g.add(&temporal_pass);
    g.add(&clamp_pass);
    g.add(&filter_pass);
}

}
