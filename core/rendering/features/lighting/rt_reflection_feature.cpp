#include <core/rendering/features/lighting/rt_reflection_feature.h>
#include <core/rendering/features/lighting/rt_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/ray_tracing_scene.h>
#include <core/rendering/resources/geometry_pool.h>
#include <algorithm>

namespace lumen {

static constexpr uint32_t TEMPORAL_HISTORY = 1u << 0;
static constexpr const char* HISTORY_NAMES[2] = { "RF_History", "RF_HistoryPrev" };
static constexpr const char* GUIDE_NAMES[2] = { "RF_Guide", "RF_GuidePrev" };
static constexpr const char* HIT_NAMES[2] = { "RF_Hit", "RF_HitPrev" };
static constexpr const char* CASCADE_IMAGES[2] = { "SunCascade0", "SunCascade1" };
static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
static constexpr uint32_t TILE = 8;
static constexpr VkDeviceSize TILES_HEADER = 4 * sizeof(uint32_t);
static constexpr VkDeviceSize RAYS_HEADER = 8 * sizeof(uint32_t);
static constexpr uint32_t BUDGET_PERCENT = 35;

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static void _read_rays(RenderGraph::Builder& b)
{
    b.read_buffer("RfRays", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | COMPUTE, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

static void _read_tiles(RenderGraph::Builder& b)
{
    b.read_buffer("RfTiles", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | COMPUTE, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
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

static uint32_t _tiles(uint32_t p_count)
{
    return (p_count + TILE - 1) / TILE;
}

static uint32_t _tile_count(uint32_t p_width, uint32_t p_height)
{
    return _tiles((p_width + 1) / 2) * _tiles((p_height + 1) / 2);
}

static uint32_t _ray_capacity(uint32_t p_width, uint32_t p_height)
{
    return ((p_width + 1) / 2) * ((p_height + 1) / 2);
}

static VkDeviceAddress _terrain(RenderGraph::CommandList& cl)
{
    auto* terrain = cl.graph->buffer("Terrain");
    return terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
}

void RtReflectionFeature::_create_passes()
{
    reset_pass.name = "RtReflectTilesReset";
    reset_pass.category = PASS_CATEGORY_GI;
    reset_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.name = "RfTiles";
        ci.size = TILES_HEADER + (VkDeviceSize)_tile_count(b.graph->width, b.graph->height) * sizeof(uint32_t);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        ci.device_local = true;
        b.create_buffer("RfTiles", ci);
        drivers::DeviceDriverVulkan::BufferCreateInfo rays_ci = ci;
        rays_ci.name = "RfRays";
        rays_ci.size = RAYS_HEADER + (VkDeviceSize)_ray_capacity(b.graph->width, b.graph->height) * sizeof(uint32_t);
        b.create_buffer("RfRays", rays_ci);
        b.write_buffer("RfTiles", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        b.write_buffer("RfRays", VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    };
    reset_pass.execute = [](RenderGraph::CommandList& cl) {
        auto* tiles = cl.graph->buffer("RfTiles");
        auto* rays = cl.graph->buffer("RfRays");
        if (!tiles || !rays) return;
        const uint32_t args[8] = { 0u, 1u, 1u, 0u, 0u, 1u, 0u, 0u };
        cl.update_buffer("Reflection tiles reset", *tiles, args, 4 * sizeof(uint32_t), 0);
        cl.update_buffer("Reflection rays reset", *rays, args, sizeof(args), 0);
    };

    classify_pass.name = "RtReflectClassify";
    classify_pass.category = PASS_CATEGORY_GI;
    classify_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image("RF_Final", _half("RF_Final"));
        b.create_image("RF_Sample", _half("RF_Sample"));
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Surface");
        _read_compute(b, "G_Albedo");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer("RfTiles", COMPUTE, STORAGE_RW);
        b.write_buffer("RfRays", COMPUTE, STORAGE_RW);
        _write_compute(b, "RF_Guide");
        _write_compute(b, "RF_Final");
        _write_compute(b, "RF_Sample");
    };
    classify_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* albedo = cl.graph->image("G_Albedo");
        auto* guide_img = cl.graph->image("RF_Guide");
        auto* final_img = cl.graph->image("RF_Final");
        auto* sample = cl.graph->image("RF_Sample");
        auto* camera = cl.graph->buffer("Camera");
        auto* tiles = cl.graph->buffer("RfTiles");
        auto* rays = cl.graph->buffer("RfRays");
        if (!depth || !normal || !surface || !albedo || !guide_img || !final_img || !sample || !camera || !tiles || !rays) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress tiles;
            VkDeviceAddress rays;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t albedo_index;
            uint32_t guide_slot;
            uint32_t final_slot;
            uint32_t sample_slot;
            uint32_t frame;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, tiles->device_address, rays->device_address, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, albedo->bindless_sampled, guide_img->bindless_storage, final_img->bindless_storage, sample->bindless_storage, frame, { (int32_t)depth->extent.width, (int32_t)depth->extent.height }, { (int32_t)std::min({ guide_img->extent.width, final_img->extent.width, sample->extent.width }), (int32_t)std::min({ guide_img->extent.height, final_img->extent.height, sample->extent.height }) } };
        cl.dd->command_bind_pipeline(cl.cmd, classify_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT reflection classify", _tiles((uint32_t)pc.half_size[0]), _tiles((uint32_t)pc.half_size[1]));
    };

    args_pass.name = "RtReflectArgs";
    args_pass.category = PASS_CATEGORY_GI;
    args_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("RfRays", COMPUTE, STORAGE_RW);
    };
    args_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* rays = cl.graph->buffer("RfRays");
        if (!rays) return;
        struct Push {
            VkDeviceAddress rays;
            uint32_t budget;
            uint32_t frame;
        } pc{ rays->device_address, std::max(_ray_capacity(cl.graph->width, cl.graph->height) * BUDGET_PERCENT / 100, 1u), frame };
        cl.dd->command_bind_pipeline(cl.cmd, args_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("RT reflection args", 1);
    };

    trace_pass.name = "RtReflectTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "G_Depth");
        _read_compute(b, "G_Normal");
        _read_compute(b, "G_Motion");
        _read_compute(b, "RF_Guide");
        _read_compute(b, "PrevSceneColor");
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
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_compute(b, name);
        }
        if (b.graph->buffer_resource("SunReceivers")) b.read_buffer("SunReceivers", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->image_resource("PlayerShadow")) _read_compute(b, "PlayerShadow");
        _read_rays(b);
        b.write_buffer("RtGiSurfels", COMPUTE, STORAGE_RW);
        b.write_buffer("RtGiSurfelList", COMPUTE, STORAGE_RW);
        _write_compute(b, "RF_Sample");
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* guide_img = cl.graph->image("RF_Guide");
        auto* sample = cl.graph->image("RF_Sample");
        auto* prev = cl.graph->image("PrevSceneColor");
        auto* scene = cl.graph->buffer("RtScene");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* surfels = cl.graph->buffer("RtGiSurfels");
        auto* rays = cl.graph->buffer("RfRays");
        if (!depth || !normal || !motion || !guide_img || !sample || !prev || !rays || !scene || !camera || !light || !geometry || !surfels) return;
        const drivers::DeviceDriverVulkan::Pipeline& pipe = ctx->geometry->rt.hardware() ? trace_hw_pipe : trace_sw_pipe;
        if (!pipe.pipeline) return;
        struct Push {
            VkDeviceAddress scene;
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress receivers;
            VkDeviceAddress surfel_cache;
            VkDeviceAddress rays;
            uint32_t cascade_index[2];
            uint32_t shadow_sampler_index;
            uint32_t sampler_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t guide_index;
            uint32_t sample_slot;
            uint32_t motion_index;
            uint32_t prev_color_index;
            uint32_t frame;
            int32_t full_size[2];
            uint32_t player_shadow_index;
        } pc{};
        auto* player_shadow = cl.graph->image("PlayerShadow");
        pc.player_shadow_index = player_shadow ? player_shadow->bindless_sampled : UINT32_MAX;
        pc.scene = scene->device_address;
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.terrain = _terrain(cl);
        auto* receivers = cl.graph->buffer("SunReceivers");
        pc.receivers = receivers ? receivers->device_address : 0;
        pc.surfel_cache = surfels->device_address;
        pc.rays = rays->device_address;
        for (uint32_t c = 0; c < 2; c++) {
            auto* cascade = cl.graph->image(CASCADE_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        pc.sampler_index = cl.dd->default_sampler.bindless_sampler;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.sample_slot = sample->bindless_storage;
        pc.motion_index = motion->bindless_sampled;
        pc.prev_color_index = gi && gi->color_ready ? prev->bindless_sampled : UINT32_MAX;
        pc.frame = frame;
        pc.full_size[0] = (int32_t)depth->extent.width;
        pc.full_size[1] = (int32_t)depth->extent.height;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("RT reflection trace", *rays, 0);
    };

    temporal_pass.name = "RtReflectTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "RF_Sample", "RF_Guide", "RF_GuidePrev", "RF_HistoryPrev", "RF_HitPrev", "G_Motion" }) _read_compute(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _read_tiles(b);
        _write_compute(b, "RF_History");
        _write_compute(b, "RF_Hit");
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image("RF_Sample");
        auto* guide_img = cl.graph->image("RF_Guide");
        auto* prev_guide = cl.graph->image("RF_GuidePrev");
        auto* prev_history = cl.graph->image("RF_HistoryPrev");
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image("RF_History");
        auto* prev_hit = cl.graph->image("RF_HitPrev");
        auto* hit_out = cl.graph->image("RF_Hit");
        auto* camera = cl.graph->buffer("Camera");
        auto* tiles = cl.graph->buffer("RfTiles");
        if (!sample || !guide_img || !prev_guide || !prev_history || !motion || !out || !prev_hit || !hit_out || !camera || !tiles) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress tiles;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t history_slot;
            uint32_t prev_hit_index;
            uint32_t hit_slot;
            uint32_t flags;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{};
        pc.camera = camera->device_address;
        pc.tiles = tiles->device_address;
        pc.sample_index = sample->bindless_sampled;
        pc.guide_index = guide_img->bindless_sampled;
        pc.prev_guide_index = prev_guide->bindless_sampled;
        pc.prev_history_index = prev_history->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.history_slot = out->bindless_storage;
        pc.prev_hit_index = prev_hit->bindless_sampled;
        pc.hit_slot = hit_out->bindless_storage;
        pc.flags = valid && ctx->frame->hiz_history_valid ? TEMPORAL_HISTORY : 0u;
        pc.full_size[0] = (int32_t)cl.graph->width;
        pc.full_size[1] = (int32_t)cl.graph->height;
        pc.half_size[0] = (int32_t)std::min(out->extent.width, sample->extent.width);
        pc.half_size[1] = (int32_t)std::min(out->extent.height, sample->extent.height);
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("RT reflection temporal", *tiles, 0);
        written = true;
    };

    filter_pass.name = "RtReflectFilter";
    filter_pass.category = PASS_CATEGORY_GI;
    filter_pass.setup = [](RenderGraph::Builder& b) {
        _read_compute(b, "RF_History");
        _read_compute(b, "RF_Guide");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        _read_tiles(b);
        _write_compute(b, "RF_Final");
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image("RF_History");
        auto* guide_img = cl.graph->image("RF_Guide");
        auto* out = cl.graph->image("RF_Final");
        auto* camera = cl.graph->buffer("Camera");
        auto* tiles = cl.graph->buffer("RfTiles");
        if (!in || !guide_img || !out || !camera || !tiles) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress tiles;
            uint32_t history_index;
            uint32_t guide_index;
            uint32_t out_slot;
            int32_t full_size[2];
            int32_t half_size[2];
        } pc{ camera->device_address, tiles->device_address, in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, { (int32_t)cl.graph->width, (int32_t)cl.graph->height }, { (int32_t)std::min(out->extent.width, in->extent.width), (int32_t)std::min(out->extent.height, in->extent.height) } };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch_indirect("RT reflection filter", *tiles, 0);
    };

}

void RtReflectionFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    if (history[0].image && history[0].extent.width == w && history[0].extent.height == h) return;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &history[i], &guide[i], &hit[i] }) {
            if (img->image) retired.emplace_back(g.epoch, std::move(*img));
            *img = {};
        }
    }
    written = valid = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &history[i], &guide[i], &hit[i] }) {
            drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
            ci.name = img == &history[i] ? "rt_reflect_history" : (img == &guide[i] ? "rt_reflect_guide" : "rt_reflect_hit");
            ci.format = img == &hit[i] ? VK_FORMAT_R16G16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
            ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
            ci.fixed_width = w;
            ci.fixed_height = h;
            ci.pool = ctx->dd->image_persistent_pool;
            *img = ctx->dd->image_create_dedicated(ci, { w, h });
        }
    }
}

void RtReflectionFeature::_collect(uint64_t p_epoch, bool p_all)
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

Error RtReflectionFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_ci.compare = true;
    sampler_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_ci.name = "rt_reflect_shadow";
    shadow_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    _create_passes();
    return Error::OK;
}

Error RtReflectionFeature::create_pipelines()
{
    classify_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_CLASSIFY_COMP", "raytracing/rt_reflect_classify.comp");
    args_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_ARGS_COMP", "raytracing/rt_reflect_args.comp");
    trace_sw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_TRACE_SW_COMP", "raytracing/rt_reflect_trace_sw.comp");
    if (ctx->geometry && ctx->geometry->rt.hardware()) trace_hw_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_TRACE_HW_COMP", "raytracing/rt_reflect_trace_hw.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_TEMPORAL_COMP", "raytracing/rt_reflect_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_RAYTRACING_RT_REFLECT_FILTER_COMP", "raytracing/rt_reflect_filter.comp");
    return Error::OK;
}

void RtReflectionFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &classify_pipe, &args_pipe, &trace_sw_pipe, &trace_hw_pipe, &temporal_pipe, &filter_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    ctx->dd->sampler_free(shadow_sampler);
    shadow_sampler = {};
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &history[i], &guide[i], &hit[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    written = valid = false;
}

void RtReflectionFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f || !f->lit || !ctx->ray_tracing || !ctx->geometry || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || !g.image_resource("G_Surface") || !g.image_resource("G_Albedo") || !g.buffer_resource("RtScene") || !g.buffer_resource("RtGiSurfels") || !g.buffer_resource("RtGiSurfelList") || !g.image_resource("PrevSceneColor") || g.width == 0 || g.height == 0) {
        written = false;
        return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!history[0].image || !guide[0].image || !hit[0].image || !classify_pipe.pipeline || !args_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline) {
        written = false;
        return;
    }

    valid = written;
    written = false;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(HISTORY_NAMES[i], &history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(HIT_NAMES[i], &hit[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.add(&reset_pass);
    g.add(&classify_pass);
    g.add(&args_pass);
    g.add(&trace_pass);
    g.add(&temporal_pass);
    g.add(&filter_pass);
}

}
