#include <core/rendering/features/lighting/screen_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

static constexpr uint32_t TRACE_HISTORY_VALID = 1u << 0;
static constexpr uint32_t DENOISE_HISTORY_VALID = 1u << 0;
static constexpr const char* ACCUM_NAMES[3][2] = { { "GI_Accum", "GI_AccumPrev" }, { "GI_AccumB", "GI_AccumBPrev" }, { "GI_AccumC", "GI_AccumCPrev" } };
static constexpr VkFormat ACCUM_FORMATS[3] = { VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R16G16_SFLOAT };
static constexpr const char* META_NAMES[2] = { "GI_Meta", "GI_MetaPrev" };

static drivers::DeviceDriverVulkan::ImageCreateInfo _half_image(const char* p_name, VkFormat p_format)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = p_format;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.5f;
    ci.height_scale = 0.5f;
    return ci;
}

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

uint32_t ScreenGiFeature::_mip_count(uint32_t p_width, uint32_t p_height)
{
    uint32_t mips = 1, m = std::max(p_width, p_height);
    while (m > 1 && mips < MIPS) { m >>= 1; mips++; }
    return mips;
}

void ScreenGiFeature::_create_depth_pass()
{
    depth_pass.name = "GiDepth";
    depth_pass.category = PASS_CATEGORY_GI;
    depth_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci = _half_image("GI_Depth", VK_FORMAT_R32_SFLOAT);
        ci.mip_levels = _mip_count((b.graph->width + 1) / 2, (b.graph->height + 1) / 2);
        b.create_image("GI_Depth", ci);
        b.create_image("GI_Normal", _half_image("GI_Normal", VK_FORMAT_R16G16_UNORM));
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _write_compute(b, "GI_Depth");
        _write_compute(b, "GI_Normal");
    };
    depth_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image("GI_Depth");
        auto* out_normal = cl.graph->image("GI_Normal");
        if (!depth || !normal || !out || !out_normal) return;

        struct Push {
            int32_t depth_size[2];
            int32_t out_size[2];
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t normal_slot;
            uint32_t mips;
            float near_z;
            float far_z;
            uint32_t mip_slot[MIPS];
        } pc{};
        pc.depth_size[0] = (int32_t)depth->extent.width;
        pc.depth_size[1] = (int32_t)depth->extent.height;
        pc.out_size[0] = (int32_t)out->extent.width;
        pc.out_size[1] = (int32_t)out->extent.height;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.normal_slot = out_normal->bindless_storage;
        pc.mips = std::min(out->mip_levels, MIPS);
        pc.near_z = ctx->frame->camera.near_z;
        pc.far_z = ctx->frame->camera.far_z;
        for (uint32_t m = 0; m < MIPS; m++) pc.mip_slot[m] = out->mip_storage_slots[std::min(m, pc.mips - 1)];

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, depth_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI depth", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };
}

void ScreenGiFeature::_create_trace_pass()
{
    trace_pass.name = "GiTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_Trace", _half_image("GI_Trace", VK_FORMAT_R16G16B16A16_SFLOAT));
        b.create_image("GI_TraceB", _half_image("GI_TraceB", VK_FORMAT_R16G16B16A16_SFLOAT));
        b.create_image("GI_TraceC", _half_image("GI_TraceC", VK_FORMAT_R16G16_SFLOAT));
        _read_compute(b, "GI_Depth");
        _read_compute(b, "GI_Normal");
        _read_compute(b, "GI_ColorHistory");
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        _write_compute(b, "GI_Trace");
        _write_compute(b, "GI_TraceB");
        _write_compute(b, "GI_TraceC");
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("GI_Depth");
        auto* normal = cl.graph->image("GI_Normal");
        auto* history = cl.graph->image("GI_ColorHistory");
        auto* out = cl.graph->image("GI_Trace");
        auto* out_b = cl.graph->image("GI_TraceB");
        auto* out_c = cl.graph->image("GI_TraceC");
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !history || !out || !out_b || !out_c || !camera) return;

        struct Push {
            VkDeviceAddress camera_addr;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t history_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t out_b_slot;
            uint32_t out_c_slot;
            uint32_t flags;
            float radius;
            float thickness;
            float proj_scale;
            int32_t half_size[2];
            int32_t full_size[2];
        } pc{};
        pc.camera_addr = camera->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.history_index = history->bindless_sampled;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.out_slot = out->bindless_storage;
        pc.out_b_slot = out_b->bindless_storage;
        pc.out_c_slot = out_c->bindless_storage;
        pc.flags = color_valid && ctx->frame->hiz_history_valid ? TRACE_HISTORY_VALID : 0u;
        pc.radius = RADIUS;
        pc.thickness = THICKNESS;
        pc.proj_scale = ctx->frame->screen_px_per_unit * 0.5f;
        pc.half_size[0] = (int32_t)out->extent.width;
        pc.half_size[1] = (int32_t)out->extent.height;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI trace", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };
}

static constexpr const char* DENOISE_READS[10] = { "GI_Trace", "GI_TraceB", "GI_TraceC", "GI_Depth", "GI_Normal", "G_Motion", "GI_AccumPrev", "GI_AccumBPrev", "GI_AccumCPrev", "GI_MetaPrev" };
static constexpr const char* DENOISE_WRITES[4] = { "GI_Accum", "GI_AccumB", "GI_AccumC", "GI_Meta" };

void ScreenGiFeature::_create_denoise_pass()
{
    denoise_pass.name = "GiDenoise";
    denoise_pass.category = PASS_CATEGORY_GI;
    denoise_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : DENOISE_READS) _read_compute(b, name);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        for (const char* name : DENOISE_WRITES) _write_compute(b, name);
    };
    denoise_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* out = cl.graph->image(DENOISE_WRITES[0]);
        if (!camera || !out) return;

        struct Push {
            VkDeviceAddress camera_addr;
            uint32_t read_index[10];
            uint32_t write_slot[4];
            uint32_t flags;
            int32_t half_size[2];
            int32_t full_size[2];
        } pc{};
        for (uint32_t i = 0; i < 10; i++) {
            auto* img = cl.graph->image(DENOISE_READS[i]);
            if (!img) return;
            pc.read_index[i] = img->bindless_sampled;
        }
        for (uint32_t i = 0; i < 4; i++) {
            auto* img = cl.graph->image(DENOISE_WRITES[i]);
            if (!img) return;
            pc.write_slot[i] = img->bindless_storage;
        }
        pc.camera_addr = camera->device_address;
        pc.flags = accum_valid && ctx->frame->hiz_history_valid ? DENOISE_HISTORY_VALID : 0u;
        pc.half_size[0] = (int32_t)out->extent.width;
        pc.half_size[1] = (int32_t)out->extent.height;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, denoise_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI denoise", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
        accum_written = true;
    };
}

drivers::DeviceDriverVulkan::Image ScreenGiFeature::_create_history(const char* p_name, VkFormat p_format, uint32_t p_width, uint32_t p_height, uint32_t p_mips)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = p_format;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.mip_levels = p_mips;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = p_width;
    ci.fixed_height = p_height;
    ci.pool = ctx->dd->image_persistent_pool;
    return ctx->dd->image_create_dedicated(ci, { p_width, p_height });
}

void ScreenGiFeature::_retire(RenderGraph& g, drivers::DeviceDriverVulkan::Image& r_image)
{
    if (r_image.image) retired.emplace_back(g.epoch, std::move(r_image));
    r_image = {};
}

void ScreenGiFeature::_retire_all(RenderGraph& g)
{
    _retire(g, color_history);
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) _retire(g, accum[k][i]);
        _retire(g, meta[i]);
    }
}

void ScreenGiFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    if (color_history.image && color_history.extent.width == w && color_history.extent.height == h) return;

    _retire_all(g);
    color_captured = color_valid = false;
    accum_written = accum_valid = false;

    color_history = _create_history("gi_color_history", VK_FORMAT_R16G16B16A16_SFLOAT, w, h, _mip_count(w, h));
    bool ok = color_history.image != VK_NULL_HANDLE;
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            accum[k][i] = _create_history("gi_accum", ACCUM_FORMATS[k], w, h, 1);
            ok = ok && accum[k][i].image != VK_NULL_HANDLE;
        }
        meta[i] = _create_history("gi_meta", VK_FORMAT_R16G16_SFLOAT, w, h, 1);
        ok = ok && meta[i].image != VK_NULL_HANDLE;
    }
    if (!ok) _retire_all(g);
}

void ScreenGiFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error ScreenGiFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.name = "ssgi_linear";
    linear_sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(linear_sampler.bindless_sampler == UINT32_MAX, Error::FAILED);
    _create_depth_pass();
    _create_trace_pass();
    _create_denoise_pass();
    return Error::OK;
}

Error ScreenGiFeature::create_pipelines()
{
    depth_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SSGI_DEPTH_COMP", "lighting/ssgi_depth.comp");
    trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SSGI_TRACE_COMP", "lighting/ssgi_trace.comp");
    denoise_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SSGI_DENOISE_COMP", "lighting/ssgi_denoise.comp");
    return Error::OK;
}

void ScreenGiFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &depth_pipe, &trace_pipe, &denoise_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(linear_sampler);
    linear_sampler = {};
    _collect(0, true);
    auto free_image = [this](drivers::DeviceDriverVulkan::Image& r_image) {
        if (r_image.image) ctx->dd->image_free(r_image);
        r_image = {};
    };
    free_image(color_history);
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) free_image(accum[k][i]);
        free_image(meta[i]);
    }
    color_captured = color_valid = false;
    accum_written = accum_valid = false;
}

void ScreenGiFeature::build(RenderGraph& g)
{
    if (!ctx->frame || !ctx->frame->screen_gi || !ctx->frame->lit || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || g.width == 0 || g.height == 0) {
        color_captured = false;
        accum_written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!color_history.image) return;

    color_valid = color_captured;
    color_captured = false;
    accum_valid = accum_written;
    accum_written = false;
    parity ^= 1u;

    g.import_image("GI_ColorHistory", &color_history, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true, true);
    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        for (uint32_t k = 0; k < 3; k++) g.import_image(ACCUM_NAMES[k][i], &accum[k][slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(META_NAMES[i], &meta[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.add(&depth_pass);
    g.add(&trace_pass);
    g.add(&denoise_pass);
}

void ScreenGiHistoryFeature::_create_capture_pass()
{
    capture_pass.name = "GiColorHistory";
    capture_pass.category = PASS_CATEGORY_GI;
    capture_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "SceneColor");
        _write_compute(b, "GI_ColorHistory");
    };
    capture_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* src = cl.graph->image("SceneColor");
        auto* out = cl.graph->image("GI_ColorHistory");
        if (!src || !out) return;

        struct Push {
            int32_t src_size[2];
            int32_t out_size[2];
            uint32_t src_index;
            uint32_t mips;
            uint32_t mip_slot[ScreenGiFeature::MIPS];
        } pc{};
        pc.src_size[0] = (int32_t)src->extent.width;
        pc.src_size[1] = (int32_t)src->extent.height;
        pc.out_size[0] = (int32_t)out->extent.width;
        pc.out_size[1] = (int32_t)out->extent.height;
        pc.src_index = src->bindless_sampled;
        pc.mips = std::min(out->mip_levels, ScreenGiFeature::MIPS);
        for (uint32_t m = 0; m < ScreenGiFeature::MIPS; m++) pc.mip_slot[m] = out->mip_storage_slots[std::min(m, pc.mips - 1)];

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, capture_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI color history", (out->extent.width + 15) / 16, (out->extent.height + 15) / 16);
        gi->color_captured = true;
    };
}

Error ScreenGiHistoryFeature::create_resources()
{
    _create_capture_pass();
    return Error::OK;
}

Error ScreenGiHistoryFeature::create_pipelines()
{
    capture_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SSGI_HISTORY_COMP", "lighting/ssgi_history.comp");
    return Error::OK;
}

void ScreenGiHistoryFeature::destroy_resources()
{
    ctx->dd->pipeline_free(capture_pipe);
    capture_pipe = {};
}

void ScreenGiHistoryFeature::build(RenderGraph& g)
{
    if (!gi || !gi->enabled || !g.image_resource("GI_ColorHistory") || !g.image_resource("SceneColor")) return;
    g.add(&capture_pass);
}

}
