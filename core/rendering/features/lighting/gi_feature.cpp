#include <core/rendering/features/lighting/gi_feature.h>
#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <cstddef>
#include <cstring>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
static constexpr const char* SHADOW_IMAGES[] = { "SunCascade0", "SunCascade1", "PlayerShadow", "SunHeightfield0", "SunHeightfield1", "SunHeightfieldOld0", "SunHeightfieldOld1" };

static constexpr uint32_t GI_FLAG_HISTORY = 1u << 0;

struct TracePush {
    VkDeviceAddress camera;
    VkDeviceAddress light;
    VkDeviceAddress sdf;
    VkDeviceAddress info;
    VkDeviceAddress geometry;
    VkDeviceAddress terrain;
    VkDeviceAddress heightfield;
    VkDeviceAddress receivers;
    VkDeviceAddress cache;
    uint32_t sampler_index;
    uint32_t frame;
    uint32_t player_shadow_index;
    uint32_t shadow_sampler_index;
    uint32_t cascade_index[2];
    uint32_t point_sampler_index;
};
static_assert(sizeof(TracePush) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);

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

static uint32_t _groups(uint32_t p_count, uint32_t p_size)
{
    return (p_count + p_size - 1) / p_size;
}

static void _read_image(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static bool _trace_push(const GiFeature& p_gi, RenderGraph::CommandList& cl, TracePush& r_pc)
{
    auto* camera = cl.graph->buffer("Camera");
    auto* light = cl.graph->buffer("DirectLight");
    auto* geometry = cl.graph->buffer("Geometry");
    auto* global = cl.graph->buffer("GlobalSdf");
    auto* terrain = cl.graph->buffer("Terrain");
    if (!camera || !light || !geometry || !global || !p_gi.sdf) return false;
    r_pc.camera = camera->device_address;
    r_pc.light = light->device_address;
    r_pc.sdf = global->device_address;
    r_pc.info = p_gi.sdf->info_address();
    r_pc.geometry = geometry->device_address;
    r_pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
    if (auto* info = cl.graph->buffer("SunHeightfieldInfo")) r_pc.heightfield = info->device_address;
    if (auto* receivers = cl.graph->buffer("SunReceivers")) r_pc.receivers = receivers->device_address;
    r_pc.cache = p_gi._header_address();
    r_pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
    r_pc.frame = p_gi.frame;
    r_pc.player_shadow_index = UINT32_MAX;
    if (auto* player = cl.graph->image("PlayerShadow")) r_pc.player_shadow_index = player->bindless_sampled;
    r_pc.shadow_sampler_index = p_gi.shadow_sampler.bindless_sampler;
    for (uint32_t c = 0; c < 2; c++) {
        auto* cascade = cl.graph->image(SHADOW_IMAGES[c]);
        r_pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
    }
    r_pc.point_sampler_index = p_gi.point_sampler.bindless_sampler;
    return true;
}

void GiFeature::_create_passes()
{
    clear_pass.name = "RadianceCacheClear";
    clear_pass.category = PASS_CATEGORY_GI;
    clear_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("RadianceCache", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        b.write_buffer("RadianceCells", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    clear_pass.execute = [this](RenderGraph::CommandList& cl) {
        cl.fill_buffer("Radiance cache clear", cache, 0);
        cl.fill_buffer("Radiance cells clear", cells, 0);
        cleared = true;
    };

    auto trace_reads = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("GlobalSdf", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        GlobalSdfFeature::read_levels(b);
        for (const char* name : SHADOW_IMAGES) {
            if (b.graph->image_resource(name)) _read_image(b, name);
        }
        for (const char* name : { "SunHeightfieldInfo", "SunReceivers" }) {
            if (b.graph->buffer_resource(name)) b.read_buffer(name, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.read_buffer("RadianceCacheHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    };

    cell_trace_pass.name = "RadianceCacheTrace";
    cell_trace_pass.category = PASS_CATEGORY_GI;
    cell_trace_pass.setup = [trace_reads](RenderGraph::Builder& b) {
        trace_reads(b);
        b.read_buffer("RadianceCells", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | COMPUTE, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RadianceCache", COMPUTE, STORAGE_RW);
    };
    cell_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        TracePush pc{};
        if (!_trace_push(*this, cl, pc)) return;
        cl.dd->command_bind_pipeline(cl.cmd, cell_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("Radiance cache trace", cells, 0);
    };

    discover_pass.name = "RadianceCacheDiscover";
    discover_pass.category = PASS_CATEGORY_GI;
    discover_pass.setup = [trace_reads](RenderGraph::Builder& b) {
        trace_reads(b);
        b.write_buffer("RadianceCache", COMPUTE, STORAGE_RW);
    };
    discover_pass.execute = [this](RenderGraph::CommandList& cl) {
        TracePush pc{};
        if (!_trace_push(*this, cl, pc)) return;
        cl.dd->command_bind_pipeline(cl.cmd, discover_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Radiance cache discover", _groups(DISCOVER_RAYS, CELL_GROUP));
    };

    gather_pass.name = "PixelGiGather";
    gather_pass.category = PASS_CATEGORY_GI;
    gather_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("GI_Cache", _half("GI_Cache"));
        for (const char* name : { "SS_Guide", "G_Depth" }) _read_image(b, name);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("RadianceCacheHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RadianceCache", COMPUTE, STORAGE_RW);
        b.write_image("GI_Cache", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    gather_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide = cl.graph->image("SS_Guide");
        auto* depth = cl.graph->image("G_Depth");
        auto* out = cl.graph->image("GI_Cache");
        auto* camera = cl.graph->buffer("Camera");
        if (!guide || !depth || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cache;
            uint32_t frame;
            uint32_t guide_index;
            uint32_t depth_index;
            uint32_t out_slot;
            uint32_t surface_index;
        } pc{ camera->device_address, _header_address(), frame, guide->bindless_sampled, depth->bindless_sampled, out->bindless_storage, UINT32_MAX };
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        cl.dd->command_bind_pipeline(cl.cmd, gather_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI gather", _groups(guide->extent.width, 8), _groups(guide->extent.height, 8));
    };

    pixel_trace_pass.name = "PixelGiTrace";
    pixel_trace_pass.category = PASS_CATEGORY_GI;
    pixel_trace_pass.setup = [trace_reads](RenderGraph::Builder& b) {
        trace_reads(b);
        b.create_image("GI_Delta", _half("GI_Delta"));
        for (const char* name : { "SS_Guide", "G_Depth", "GI_Cache" }) _read_image(b, name);
        b.write_buffer("RadianceCache", COMPUTE, STORAGE_RW);
        b.write_image("GI_Delta", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    pixel_trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide = cl.graph->image("SS_Guide");
        auto* depth = cl.graph->image("G_Depth");
        auto* base = cl.graph->image("GI_Cache");
        auto* out = cl.graph->image("GI_Delta");
        if (!guide || !depth || !base || !out) return;
        struct Push {
            TracePush trace;
            uint32_t guide_index;
            uint32_t depth_index;
            uint32_t cache_index;
            uint32_t out_slot;
            uint32_t mode;
        } pc{};
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        static_assert(offsetof(Push, guide_index) == 104, "pixel_gi_trace.comp push layout");
        if (!_trace_push(*this, cl, pc.trace)) return;
        const PixelRaysMode& m = PIXEL_RAYS_MODES[pixel_rays_frame];
        pc.guide_index = guide->bindless_sampled;
        pc.depth_index = depth->bindless_sampled;
        pc.cache_index = base->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.mode = m.block | (m.rays << 8u);
        cl.dd->command_bind_pipeline(cl.cmd, pixel_trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI trace", _groups(_groups(guide->extent.width, m.block), 8), _groups(_groups(guide->extent.height, m.block), 8));
    };

    pixel_resolve_pass.name = "PixelGiResolve";
    pixel_resolve_pass.category = PASS_CATEGORY_GI;
    pixel_resolve_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_image("GI_Sample", _half("GI_Sample"));
        for (const char* name : { "SS_Guide", "GI_Cache" }) _read_image(b, name);
        if (pixel_rays_frame != PIXEL_RAYS_OFF) _read_image(b, "GI_Delta");
        b.write_image("GI_Sample", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    pixel_resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide = cl.graph->image("SS_Guide");
        auto* base = cl.graph->image("GI_Cache");
        auto* out = cl.graph->image("GI_Sample");
        if (!guide || !base || !out) return;
        auto* delta = pixel_rays_frame != PIXEL_RAYS_OFF ? cl.graph->image("GI_Delta") : nullptr;
        struct Push {
            uint32_t guide_index;
            uint32_t cache_index;
            uint32_t delta_index;
            uint32_t out_slot;
            uint32_t block;
        } pc{ guide->bindless_sampled, base->bindless_sampled, delta ? delta->bindless_sampled : base->bindless_sampled, out->bindless_storage, delta ? PIXEL_RAYS_MODES[pixel_rays_frame].block : 0u };
        cl.dd->command_bind_pipeline(cl.cmd, pixel_resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI resolve", _groups(guide->extent.width, 8), _groups(guide->extent.height, 8));
    };

    resolve_pass.name = "RadianceCacheResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("RadianceCacheHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RadianceCache", COMPUTE, STORAGE_RW);
        b.write_buffer("RadianceCells", COMPUTE, STORAGE_RW);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        VkDeviceAddress header = _header_address();
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(header), &header);
        cl.dispatch("Radiance cache resolve", _groups(CACHE_CAPACITY, 64));
    };

    args_pass.name = "RadianceCacheArgs";
    args_pass.category = PASS_CATEGORY_GI;
    args_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("RadianceCacheHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_buffer("RadianceCells", COMPUTE, STORAGE_RW);
    };
    args_pass.execute = [this](RenderGraph::CommandList& cl) {
        VkDeviceAddress header = _header_address();
        cl.dd->command_bind_pipeline(cl.cmd, args_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(header), &header);
        cl.dispatch("Radiance cache args", 1);
    };

    debug_pass.name = "RadianceCacheDebug";
    debug_pass.category = PASS_CATEGORY_GI;
    debug_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "RadianceCache_Debug";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("RadianceCache_Debug", ci);
        _read_image(b, "G_Depth");
        _read_image(b, "G_Normal");
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("RadianceCacheHeader", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("RadianceCache", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.write_image("RadianceCache_Debug", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    debug_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image("RadianceCache_Debug");
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cache;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t width;
            uint32_t height;
            uint32_t mode;
            uint32_t surface_index;
        } pc{ camera->device_address, _header_address(), depth->bindless_sampled, normal->bindless_sampled, out->bindless_storage, std::min(out->extent.width, depth->extent.width), std::min(out->extent.height, depth->extent.height), view, UINT32_MAX };
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        cl.dd->command_bind_pipeline(cl.cmd, debug_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Radiance cache debug", _groups(pc.width, 8), _groups(pc.height, 8));
    };

    temporal_pass.name = "PixelGiTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "GI_Sample", "SS_Guide", "SS_GuidePrev", "GI_HistoryPrev", "G_Motion" }) _read_image(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_image("GI_History", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("GI_Sample");
        auto* guide = cl.graph->image("SS_Guide");
        auto* prev_guide = cl.graph->image("SS_GuidePrev");
        auto* prev_history = cl.graph->image("GI_HistoryPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image("GI_History");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide || !prev_guide || !prev_history || !motion || !out || !camera) return;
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
        } pc{ camera->device_address, sample->bindless_sampled, guide->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, ((gi_valid && ctx->frame->hiz_history_valid) ? GI_FLAG_HISTORY : 0u) | (PIXEL_RAYS_MODES[pixel_rays_frame].frames << 8u), { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min({ sample->extent.width, guide->extent.width, out->extent.width }), (int32_t)std::min({ sample->extent.height, guide->extent.height, out->extent.height }) } };
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Pixel GI temporal", _groups(pc.half_size[0], 8), _groups(pc.half_size[1], 8));
        gi_written = true;
    };

    static constexpr const char* BLUR_IN[3] = { "GI_History", "GI_Blur", "GI_Blur2" };
    static constexpr const char* BLUR_OUT[3] = { "GI_Blur", "GI_Blur2", "GI_Filtered" };
    static constexpr const char* BLUR_NAMES[3] = { "PixelGiFilter0", "PixelGiFilter1", "PixelGiFilter2" };
    for (uint32_t i = 0; i < 3; i++) {
        RenderGraph::Pass& pass = filter_pass[i];
        pass.name = BLUR_NAMES[i];
        pass.category = PASS_CATEGORY_GI;
        pass.setup = [i](RenderGraph::Builder& b) {
            b.create_image(BLUR_OUT[i], _half(BLUR_OUT[i]));
            _read_image(b, BLUR_IN[i]);
            _read_image(b, "SS_Guide");
            b.write_image(BLUR_OUT[i], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        };
        pass.execute = [this, i](RenderGraph::CommandList& cl) {
            auto* in = cl.graph->image(BLUR_IN[i]);
            auto* guide = cl.graph->image("SS_Guide");
            auto* out = cl.graph->image(BLUR_OUT[i]);
            if (!in || !guide || !out) return;
            struct Push {
                uint32_t history_index;
                uint32_t guide_index;
                uint32_t out_slot;
                int32_t step;
                int32_t half_size[2];
            } pc{ in->bindless_sampled, guide->bindless_sampled, out->bindless_storage, (int32_t)(1u << i), { (int32_t)std::min({ in->extent.width, guide->extent.width, out->extent.width }), (int32_t)std::min({ in->extent.height, guide->extent.height, out->extent.height }) } };
            cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(BLUR_NAMES[i], _groups(pc.half_size[0], 8), _groups(pc.half_size[1], 8));
        };
    }
}

void GiFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    if (gi_history[0].image && gi_history[0].extent.width == w && gi_history[0].extent.height == h) return;
    for (drivers::DeviceDriverVulkan::Image* p : { &gi_history[0], &gi_history[1] }) {
        drivers::DeviceDriverVulkan::Image& img = *p;
        if (img.image) retired.emplace_back(g.epoch, std::move(img));
        img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "gi_history";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = w;
        ci.fixed_height = h;
        ci.pool = ctx->dd->image_persistent_pool;
        img = ctx->dd->image_create_dedicated(ci, { w, h });
    }
    gi_written = gi_valid = false;
}

void GiFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error GiFeature::create_resources()
{
    const VkDeviceSize checksums = (VkDeviceSize)CACHE_CAPACITY * sizeof(uint32_t);
    accum_offset = checksums;
    entries_offset = accum_offset + (VkDeviceSize)CACHE_CAPACITY * sizeof(uvec4);
    anchors_offset = entries_offset + (VkDeviceSize)CACHE_CAPACITY * 64;
    const VkDeviceSize total = anchors_offset + (VkDeviceSize)CACHE_CAPACITY * sizeof(vec4);
    cache = ctx->dd->buffer_create({ .size = total, .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, .device_local = true, .name = "radiance_cache" });
    LUMEN_ERR_FAIL_COND_V(!cache.buffer, Error::FAILED);
    cells = ctx->dd->buffer_create({ .size = CELL_LIST_OFFSET + (VkDeviceSize)CACHE_CAPACITY * sizeof(uint32_t), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, .device_local = true, .name = "radiance_cells" });
    LUMEN_ERR_FAIL_COND_V(!cells.buffer, Error::FAILED);
    const uint32_t frames = std::max(ctx->graph->frame_count, 1u);
    for (uint32_t i = 0; i < frames; i++) {
        headers.push_back(ctx->dd->buffer_create({ .size = sizeof(CacheGpu), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .name = "radiance_cache_header" }));
        LUMEN_ERR_FAIL_COND_V(!headers.back().mapped, Error::FAILED);
    }
    drivers::DeviceDriverVulkan::SamplerCreateInfo shadow_ci{};
    shadow_ci.filter = VK_FILTER_LINEAR;
    shadow_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    shadow_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    shadow_ci.compare = true;
    shadow_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    shadow_ci.name = "gi_shadow";
    shadow_sampler = ctx->dd->sampler_create(shadow_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    drivers::DeviceDriverVulkan::SamplerCreateInfo point_ci{};
    point_ci.filter = VK_FILTER_NEAREST;
    point_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    point_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    point_ci.name = "gi_point";
    point_sampler = ctx->dd->sampler_create(point_ci);
    LUMEN_ERR_FAIL_COND_V(!point_sampler.sampler, Error::FAILED);
    cleared = false;
    _create_passes();
    return Error::OK;
}

Error GiFeature::create_pipelines()
{
    cell_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_TRACE_COMP", "lighting/radiance_cache_trace.comp");
    discover_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_DISCOVER_COMP", "lighting/radiance_cache_discover.comp");
    gather_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PIXEL_GI_GATHER_COMP", "lighting/pixel_gi_gather.comp");
    pixel_trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PIXEL_GI_TRACE_COMP", "lighting/pixel_gi_trace.comp");
    pixel_resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_PIXEL_GI_RESOLVE_COMP", "lighting/pixel_gi_resolve.comp");
    resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_RESOLVE_COMP", "lighting/radiance_cache_resolve.comp");
    args_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_ARGS_COMP", "lighting/radiance_cache_args.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SS_TEMPORAL_COMP", "lighting/ss_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_BLUR_COMP", "lighting/gi_blur.comp");
    debug_pipe = _compute_pipeline(L"SHADERS_LIGHTING_RADIANCE_CACHE_DEBUG_COMP", "lighting/radiance_cache_debug.comp");
    return Error::OK;
}

void GiFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &cell_trace_pipe, &discover_pipe, &gather_pipe, &pixel_trace_pipe, &pixel_resolve_pipe, &resolve_pipe, &args_pipe, &temporal_pipe, &filter_pipe, &debug_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(shadow_sampler);
    ctx->dd->sampler_free(point_sampler);
    shadow_sampler = {};
    point_sampler = {};
    if (cache.buffer) ctx->dd->buffer_free(cache);
    cache = {};
    if (cells.buffer) ctx->dd->buffer_free(cells);
    cells = {};
    for (drivers::DeviceDriverVulkan::Buffer& b : headers) ctx->dd->buffer_free(b);
    headers.clear();
    _collect(0, true);
    for (drivers::DeviceDriverVulkan::Image* p : { &gi_history[0], &gi_history[1] }) {
        drivers::DeviceDriverVulkan::Image& img = *p;
        if (img.image) ctx->dd->image_free(img);
        img = {};
    }
    gi_written = gi_valid = cleared = false;
}

void GiFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    const bool ready = enabled && f && f->lit && sdf && sdf->active && screen_space && screen_space->active && cache.buffer && cells.buffer && !headers.empty()
        && g.image_resource("SS_Guide") && g.image_resource("SS_GuidePrev") && g.image_resource("G_Motion") && g.image_resource("G_Depth") && g.image_resource("G_Normal");
    if (!ready) {
        gi_written = false;
        return;
    }
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &cell_trace_pipe, &discover_pipe, &gather_pipe, &pixel_trace_pipe, &pixel_resolve_pipe, &resolve_pipe, &args_pipe, &temporal_pipe, &filter_pipe, &debug_pipe }) {
        if (!p->pipeline) {
            gi_written = false;
            return;
        }
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!gi_history[0].image || !gi_history[1].image) {
        gi_written = false;
        return;
    }

    slot = g.current_frame % (uint32_t)headers.size();
    frame++;
    view = f->cache_view;
    pixel_rays_frame = std::min(pixel_rays, (uint32_t)PIXEL_RAYS_COUNT - 1);
    CacheGpu h{};
    h.checksums = cache.device_address;
    h.accum = cache.device_address + accum_offset;
    h.entries = cache.device_address + entries_offset;
    h.anchors = cache.device_address + anchors_offset;
    h.cells = cells.device_address;
    h.cell_budget = CELL_RAY_BUDGET;
    h.camera = vec4(vec3(f->camera.position), 0.0f);
    h.mask = CACHE_CAPACITY - 1;
    h.frame = frame;
    h.stale_frames = CACHE_STALE_FRAMES;
    h.base_cell = CACHE_BASE_CELL;
    h.lod_scale = CACHE_LOD_SCALE;
    h.wake_radius = WAKE_RADIUS;
    for (const GlobalSdfFeature::Moved& m : sdf->moved) {
        if (h.wake_count < MAX_WAKE) {
            h.wake_min[h.wake_count] = vec4(m.bounds_min, 0.0f);
            h.wake_max[h.wake_count] = vec4(m.bounds_max, 0.0f);
            h.wake_count++;
        } else {
            h.wake_min[MAX_WAKE - 1] = vec4(glm::min(vec3(h.wake_min[MAX_WAKE - 1]), m.bounds_min), 0.0f);
            h.wake_max[MAX_WAKE - 1] = vec4(glm::max(vec3(h.wake_max[MAX_WAKE - 1]), m.bounds_max), 0.0f);
        }
    }
    std::memcpy(headers[slot].mapped, &h, sizeof(h));

    gi_valid = gi_written && screen_space->guide_valid;
    gi_written = false;
    gi_parity ^= 1u;
    static constexpr const char* HISTORY_NAMES[2] = { "GI_History", "GI_HistoryPrev" };
    for (uint32_t i = 0; i < 2; i++) {
        g.import_image(HISTORY_NAMES[i], &gi_history[gi_parity ^ i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_buffer("RadianceCache", &cache, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT, true);
    g.import_buffer("RadianceCells", &cells, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT, true);
    g.import_buffer("RadianceCacheHeader", &headers[slot], COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    if (!cleared) g.add(&clear_pass);
    g.add(&cell_trace_pass);
    g.add(&discover_pass);
    g.add(&gather_pass);
    if (pixel_rays_frame != PIXEL_RAYS_OFF) g.add(&pixel_trace_pass);
    g.add(&pixel_resolve_pass);
    g.add(&resolve_pass);
    g.add(&args_pass);
    g.add(&temporal_pass);
    g.add(&filter_pass[0]);
    g.add(&filter_pass[1]);
    g.add(&filter_pass[2]);
    if (view != 0) g.add(&debug_pass);
}

}
