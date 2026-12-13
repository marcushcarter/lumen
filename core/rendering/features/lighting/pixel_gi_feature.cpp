#include <core/rendering/features/lighting/pixel_gi_feature.h>
#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <core/rendering/features/lighting/gi_cache_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <string>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_READ = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
static constexpr const char* TRACE_BUFFERS[6] = { "TraceStaticNodes", "TraceStaticInstances", "TraceDynamicNodes", "TraceDynamicInstances", "ProxySkinned", "ProxyMaterials" };
static constexpr const char* HISTORY_NAMES[2] = { "GI_History", "GI_HistoryPrev" };
static constexpr const char* POSITION_NAMES[2] = { "GI_Position", "GI_PositionPrev" };
static constexpr const char* FILTER_TEMP[3] = { "GI_FilterA", "GI_FilterB", "GI_FilterC" };
static constexpr const char* RAW_NAME = "GI_Raw";
static constexpr const char* GATHER_NAME = "GI_Gather";
static constexpr const char* TILES_NAME = "GiTiles";
static constexpr const char* OUT_NAME = "Diffuse_GI";
static constexpr const char* CACHE_NAME = "GiCache";
static constexpr uint32_t FILTER_STEPS[4][4] = { { 1, 0, 0, 0 }, { 1, 3, 0, 0 }, { 1, 2, 4, 0 }, { 1, 2, 4, 8 } };

static const char* _filter_in(uint32_t p_pass)
{
    return p_pass == 0 ? HISTORY_NAMES[0] : FILTER_TEMP[std::min<uint32_t>(p_pass, std::size(FILTER_TEMP)) - 1];
}

static const char* _filter_out(uint32_t p_pass, uint32_t p_count)
{
    return p_pass + 1 >= p_count || p_pass >= std::size(FILTER_TEMP) ? OUT_NAME : FILTER_TEMP[p_pass];
}

static drivers::DeviceDriverVulkan::ImageCreateInfo _half_image(const char* p_name)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.width_scale = 0.5f;
    ci.height_scale = 0.5f;
    return ci;
}

static void _read_image(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

void PixelGIFeature::_create_passes()
{
    pixel_pass.name = "GiPixelRays";
    pixel_pass.category = PASS_CATEGORY_GI;
    pixel_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo raw_ci = _half_image(RAW_NAME);
        raw_ci.format = VK_FORMAT_R32G32B32A32_SFLOAT;
        b.create_image(RAW_NAME, raw_ci);
        b.write_image(RAW_NAME, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_image(POSITION_NAMES[0], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        _read_image(b, "G_Depth");
        _read_image(b, "G_Normal");
        _read_image(b, "G_Motion");
        if (SCREEN_TRACE) {
            for (const char* name : { "G_Albedo", "G_Emissive" }) {
                if (b.graph->image_resource(name)) _read_image(b, name);
            }
        }
        if (cache && cache->running) b.write_buffer(CACHE_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        for (const char* name : TRACE_BUFFERS) {
            if (b.graph->buffer_resource(name)) b.read_buffer(name, COMPUTE, STORAGE_READ);
        }
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, STORAGE_READ);
            b.read_buffer("TerrainHeights", COMPUTE, STORAGE_READ);
        }
        SdfFeature::read(b);
        SunShadowFeature::read(b);
    };
    pixel_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* terrain = cl.graph->buffer("Terrain");
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image(RAW_NAME);
        auto* motion = cl.graph->image("G_Motion");
        auto* cur_position = cl.graph->image(POSITION_NAMES[0]);
        if (!camera || !light || !geometry || !depth || !normal || !out || !motion || !cur_position) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress direct_light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress static_nodes;
            VkDeviceAddress static_instances;
            VkDeviceAddress dynamic_nodes;
            VkDeviceAddress dynamic_instances;
            VkDeviceAddress skinned;
            VkDeviceAddress materials;
            VkDeviceAddress cache;
            VkDeviceAddress sdf;
            VkDeviceAddress shadows;
            uint32_t depth_out;
            uint32_t normal_surface;
            uint32_t frame;
            uint32_t counts;
            uint32_t albedo_emissive;
            uint32_t motion_position;
        } pc{};
        if (cache && cache->running) pc.cache = cache->cache.device_address;
        pc.albedo_emissive = 0xFFFFFFFFu;
        if (auto* albedo = SCREEN_TRACE && cl.graph->image_resource("G_Surface") ? cl.graph->image("G_Albedo") : nullptr) {
            auto* emissive = cl.graph->image("G_Emissive");
            pc.albedo_emissive = (albedo->bindless_sampled & 0xFFFFu) | ((emissive ? emissive->bindless_sampled : 0xFFFFu) << 16);
        }
        pc.motion_position = (motion->bindless_sampled & 0xFFFFu) | (cur_position->bindless_storage << 16);
        pc.camera = camera->device_address;
        pc.direct_light = light->device_address;
        pc.geometry = geometry->device_address;
        pc.terrain = terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0;
        pc.depth_out = (depth->bindless_sampled & 0xFFFFu) | (out->bindless_storage << 16);
        uint32_t surface_index = 0xFFFFu;
        pc.sdf = SdfFeature::address(cl);
        pc.shadows = SunShadowFeature::address(cl);
        pc.frame = cache && cache->running ? cache->frame : frame;
        if (auto* surface = cl.graph->image("G_Surface")) surface_index = surface->bindless_sampled;
        pc.normal_surface = (normal->bindless_sampled & 0xFFFFu) | (surface_index << 16);
        auto* s_nodes = cl.graph->buffer("TraceStaticNodes");
        auto* s_instances = cl.graph->buffer("TraceStaticInstances");
        auto* d_nodes = cl.graph->buffer("TraceDynamicNodes");
        auto* d_instances = cl.graph->buffer("TraceDynamicInstances");
        if (trace && s_nodes && s_instances) {
            pc.static_nodes = s_nodes->device_address;
            pc.static_instances = s_instances->device_address;
            pc.counts |= std::min(trace->static_count, 0xFFFFu);
        }
        if (trace && d_nodes && d_instances) {
            pc.dynamic_nodes = d_nodes->device_address;
            pc.dynamic_instances = d_instances->device_address;
            pc.counts |= std::min(trace->dynamic_count, 0xFFFFu) << 16;
            if (auto* skinned = cl.graph->buffer("ProxySkinned")) pc.skinned = skinned->device_address;
        }
        if (auto* materials = cl.graph->buffer("ProxyMaterials")) pc.materials = materials->device_address;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pixel_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI pixel rays", (out->extent.width + 15) / 16, (out->extent.height + 15) / 16);
    };

    tile_pass.name = "GiTileFit";
    tile_pass.category = PASS_CATEGORY_GI;
    tile_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { RAW_NAME, POSITION_NAMES[0] }) _read_image(b, name);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_buffer(TILES_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    tile_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* raw = cl.graph->image(RAW_NAME);
        auto* guide = cl.graph->image(POSITION_NAMES[0]);
        auto* depth = cl.graph->image("G_Depth");
        auto* camera = cl.graph->buffer("Camera");
        if (!raw || !guide || !depth || !camera || !tiles.buffer) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress cur;
            VkDeviceAddress prev;
            uint32_t raw_index;
            uint32_t position_index;
            uint32_t tiles[2];
            uint32_t half_size[2];
            uint32_t full_size[2];
            uint32_t prev_valid;
            float decay;
        } pc{ camera->device_address, tile_address(parity), tile_address(parity ^ 1u), raw->bindless_sampled, guide->bindless_sampled, { tiles_x, tiles_y }, { std::min(raw->extent.width, guide->extent.width), std::min(raw->extent.height, guide->extent.height) }, { depth->extent.width, depth->extent.height }, valid ? 1u : 0u, TILE_DECAY };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, tile_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI tile fit", tiles_x, tiles_y);
    };

    gather_pass.name = "GiGather";
    gather_pass.category = PASS_CATEGORY_GI;
    gather_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(GATHER_NAME, _half_image(GATHER_NAME));
        _read_image(b, POSITION_NAMES[0]);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer(TILES_NAME, COMPUTE, STORAGE_READ);
        b.write_image(GATHER_NAME, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    gather_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* guide = cl.graph->image(POSITION_NAMES[0]);
        auto* out = cl.graph->image(GATHER_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!guide || !out || !camera || !tiles.buffer) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress tiles_buf;
            uint32_t position_index;
            uint32_t out_slot;
            uint32_t tiles[2];
            uint32_t half_size[2];
        } pc{ camera->device_address, tile_address(parity), guide->bindless_sampled, out->bindless_storage, { tiles_x, tiles_y }, { std::min(guide->extent.width, out->extent.width), std::min(guide->extent.height, out->extent.height) } };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, gather_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI gather", (pc.half_size[0] + 7) / 8, (pc.half_size[1] + 7) / 8);
    };

    temporal_pass.name = "GiTemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { GATHER_NAME, "G_Motion", HISTORY_NAMES[1], POSITION_NAMES[0], POSITION_NAMES[1] }) _read_image(b, name);
        if (b.graph->buffer_resource(CACHE_NAME)) b.read_buffer(CACHE_NAME, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_image(HISTORY_NAMES[0], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* raw = cl.graph->image(GATHER_NAME);
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* prev_history = cl.graph->image(HISTORY_NAMES[1]);
        auto* prev_position = cl.graph->image(POSITION_NAMES[1]);
        auto* cur_history = cl.graph->image(HISTORY_NAMES[0]);
        auto* cur_position = cl.graph->image(POSITION_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!raw || !depth || !motion || !prev_history || !prev_position || !cur_history || !cur_position || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t raw_index;
            uint32_t motion_index;
            uint32_t position_index;
            uint32_t prev_history_index;
            uint32_t prev_position_index;
            uint32_t history_slot;
            uint32_t history_valid;
            uint32_t size[2];
            uint32_t half_size[2];
            float frames_max;
            VkDeviceAddress cache;
        } pc{ camera->device_address, raw->bindless_sampled, motion->bindless_sampled, cur_position->bindless_sampled, prev_history->bindless_sampled, prev_position->bindless_sampled, cur_history->bindless_storage, (valid && ctx->frame->hiz_history_valid) ? 1u : 0u, { depth->extent.width, depth->extent.height }, { std::min(raw->extent.width, cur_history->extent.width), std::min(raw->extent.height, cur_history->extent.height) }, FRAMES_MAX, cache && cache->running ? cache->cache.device_address : 0 };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI temporal", (pc.half_size[0] + 7) / 8, (pc.half_size[1] + 7) / 8);
        written = true;
    };

    for (uint32_t i = 0; i < FILTER_PASSES; i++) {
        RenderGraph::Pass& pass = filter_passes[i];
        pass.name = std::string("GiFilter") + std::to_string(i);
        pass.category = PASS_CATEGORY_GI;
        pass.setup = [this, i](RenderGraph::Builder& b) {
            const char* out_name = _filter_out(i, filter_active);
            b.create_image(out_name, _half_image(out_name));
            for (const char* name : { _filter_in(i), POSITION_NAMES[0] }) _read_image(b, name);
            b.write_image(out_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        };
        pass.execute = [this, i](RenderGraph::CommandList& cl) {
            const uint32_t count = filter_active;
            auto* in = cl.graph->image(_filter_in(i));
            auto* guide = cl.graph->image(POSITION_NAMES[0]);
            auto* out = cl.graph->image(_filter_out(i, count));
            if (!in || !guide || !out) return;
            const auto& eye = ctx->frame->camera.position;
            struct Push {
                float eye[3];
                uint32_t in_index;
                uint32_t position_index;
                uint32_t out_slot;
                uint32_t step;
                uint32_t final_pass;
                uint32_t half_size[2];
            } pc{ { eye.x, eye.y, eye.z }, in->bindless_sampled, guide->bindless_sampled, out->bindless_storage, FILTER_STEPS[count - 1][i], i + 1 == count ? 1u : 0u, { std::min({ in->extent.width, out->extent.width, guide->extent.width }), std::min({ in->extent.height, out->extent.height, guide->extent.height }) } };
            static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
            cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("GI filter", (pc.half_size[0] + 7) / 8, (pc.half_size[1] + 7) / 8);
        };
    }
}

Error PixelGIFeature::create_resources()
{
    reset();
    _create_passes();
    return Error::OK;
}

Error PixelGIFeature::create_pipelines()
{
    pixel_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_PIXEL_COMP", "lighting/gi_pixel.comp");
    tile_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_TILE_FIT_COMP", "lighting/gi_tile_fit.comp");
    gather_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_GATHER_COMP", "lighting/gi_gather.comp");
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_TEMPORAL_COMP", "lighting/gi_temporal.comp");
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_FILTER_COMP", "lighting/gi_filter.comp");
    return Error::OK;
}

void PixelGIFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &pixel_pipe, &tile_pipe, &gather_pipe, &temporal_pipe, &filter_pipe }) {
        if (p->pipeline) ctx->dd->pipeline_free(*p);
        *p = {};
    }
    _collect(0, true);
    if (tiles.buffer) ctx->dd->buffer_free(tiles);
    tiles = {};
    tiles_x = tiles_y = 0;
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &history[i], &position[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    reset();
}

void PixelGIFeature::build(RenderGraph& g)
{
    running = false;
    tiles_ready = false;
    const FrameData* f = ctx->frame;
    if (!f || !f->lit || f->dev || g.width == 0 || g.height == 0) return;
    if (!pixel_pipe.pipeline || !tile_pipe.pipeline || !gather_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline) return;
    for (const char* name : { "G_Depth", "G_Normal", "G_Motion" }) {
        if (!g.image_resource(name)) return;
    }
    for (const char* name : { "Camera", "Geometry", "DirectLight" }) {
        if (!g.buffer_resource(name)) return;
    }
    _collect(g.epoch, false);
    _histories_fit(g);
    if (!history[0].image || !position[0].image || !tiles.buffer) return;
    frame++;
    valid = written;
    written = false;
    parity ^= 1u;
    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(HISTORY_NAMES[i], &history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(POSITION_NAMES[i], &position[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_buffer(TILES_NAME, &tiles, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    g.add(&pixel_pass);
    running = true;
}

void PixelGIFeature::build_denoise(RenderGraph& g)
{
    if (!running) return;
    g.add(&tile_pass);
    g.add(&gather_pass);
    tiles_ready = true;
    g.add(&temporal_pass);
    filter_active = std::clamp(filter_count, 1u, FILTER_PASSES);
    for (uint32_t i = 0; i < filter_active; i++) g.add(&filter_passes[i]);
}

void GiLateFeature::build(RenderGraph& g)
{
    if (cache) cache->build_resolve(g);
    if (gi) gi->build_denoise(g);
    if (cache) cache->build_debug(g);
}

void PixelGIFeature::_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    const uint32_t tx = (w + TILE_HALF - 1) / TILE_HALF;
    const uint32_t ty = (h + TILE_HALF - 1) / TILE_HALF;
    if (history[0].image && history[0].extent.width == w && history[0].extent.height == h && tiles.buffer && tiles_x == tx && tiles_y == ty) return;
    if (tiles.buffer) retired_buffers.emplace_back(g.epoch, std::move(tiles));
    tiles = {};
    tiles_x = tx;
    tiles_y = ty;
    drivers::DeviceDriverVulkan::BufferCreateInfo tci{};
    tci.size = 2 * tile_half_bytes();
    tci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    tci.device_local = true;
    tci.name = TILES_NAME;
    tiles = ctx->dd->buffer_create(tci);
    auto make = [&](drivers::DeviceDriverVulkan::Image& r_img, const char* p_name, VkFormat p_format) {
        if (r_img.image) retired.emplace_back(g.epoch, std::move(r_img));
        r_img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = p_name;
        ci.format = p_format;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = w;
        ci.fixed_height = h;
        ci.pool = ctx->dd->image_persistent_pool;
        r_img = ctx->dd->image_create_dedicated(ci, { w, h });
    };
    for (uint32_t i = 0; i < 2; i++) {
        make(history[i], "gi_history", VK_FORMAT_R16G16B16A16_SFLOAT);
        make(position[i], "gi_position", VK_FORMAT_R32G32B32A32_SFLOAT);
    }
    reset();
}

void PixelGIFeature::_collect(uint64_t p_epoch, bool p_all)
{
    for (size_t i = 0; i < retired_buffers.size();) {
        if (p_all || p_epoch >= retired_buffers[i].first + ctx->graph->frame_count) {
            ctx->dd->buffer_free(retired_buffers[i].second);
            retired_buffers[i] = std::move(retired_buffers.back());
            retired_buffers.pop_back();
        } else {
            ++i;
        }
    }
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

}

