#include <core/rendering/features/lighting/surfel_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstring>
#include <string>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 STORAGE_READ = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
static constexpr VkAccessFlags2 STORAGE_RW = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

static constexpr const char* CASCADE_IMAGES[3] = { "SunCascade0", "SunCascade1", "SunCascade2" };
static constexpr const char* GI_HISTORY_NAMES[2] = { "Surfel_GIHistory", "Surfel_GIHistoryPrev" };
static constexpr const char* GI_POSITION_NAMES[2] = { "Surfel_GIPosition", "Surfel_GIPositionPrev" };
static constexpr const char* GI_FILTER_TEMP[3] = { "Surfel_GIFilterA", "Surfel_GIFilterB", "Surfel_GIFilterC" };
static constexpr uint32_t GI_FILTER_STEPS[4][4] = { { 4, 0, 0, 0 }, { 1, 3, 0, 0 }, { 1, 2, 4, 0 }, { 1, 2, 4, 8 } };

static const char* _gi_filter_in(uint32_t p_pass)
{
    return p_pass == 0 ? "Surfel_GIHistory" : GI_FILTER_TEMP[std::min<uint32_t>(p_pass, std::size(GI_FILTER_TEMP)) - 1];
}

static const char* _gi_filter_out(uint32_t p_pass, uint32_t p_count)
{
    return p_pass + 1 >= p_count || p_pass >= std::size(GI_FILTER_TEMP) ? "Surfel_GI" : GI_FILTER_TEMP[p_pass];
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

static drivers::DeviceDriverVulkan::BufferCreateInfo _device_buffer(VkDeviceSize p_size, const char* p_name = nullptr)
{
    drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
    ci.size = p_size;
    ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    ci.device_local = true;
    ci.name = p_name;
    return ci;
}

void SurfelFeature::_create_passes()
{
    init_pass.name = "SurfelInit";
    init_pass.category = PASS_CATEGORY_GI;
    init_pass.never_cull = true;
    init_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("SurfelAnchors", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelPool", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelIrradiance", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelMoments", COMPUTE, STORAGE_RW);
    };
    init_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            VkDeviceAddress anchors;
            VkDeviceAddress pool;
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
        } pc{ anchors.device_address, pool.device_address, irradiance.device_address, moments.device_address };
        cl.dd->command_bind_pipeline(cl.cmd, init_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel init", CAPACITY / 64);
    };

    update_pass.name = "SurfelUpdate";
    update_pass.category = PASS_CATEGORY_GI;
    update_pass.never_cull = true;
    update_pass.setup = [](RenderGraph::Builder& b) {
        b.create_buffer("Surfels", _device_buffer(SURFELS_SIZE));
        b.create_buffer("SurfelTiles", _device_buffer(TILES_SIZE));
        b.create_buffer("SurfelRects", _device_buffer(RECTS_SIZE));
        _read_image(b, "G_Depth");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", COMPUTE, STORAGE_READ);
        b.read_buffer("Transforms", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelEntities", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelIrradiance", COMPUTE, STORAGE_RW);
        b.read_buffer("SurfelMoments", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelAnchors", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelPool", VK_PIPELINE_STAGE_2_TRANSFER_BIT | COMPUTE, VK_ACCESS_2_TRANSFER_WRITE_BIT | STORAGE_RW);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelRects", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelTiles", VK_PIPELINE_STAGE_2_TRANSFER_BIT | COMPUTE, VK_ACCESS_2_TRANSFER_WRITE_BIT | STORAGE_RW);
    };
    update_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* camera = cl.graph->buffer("Camera");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        auto* entities = cl.graph->buffer("SurfelEntities");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* rects = cl.graph->buffer("SurfelRects");
        if (!depth || !camera || !instances || !transforms || !entities || !surfels || !tiles || !rects) return;
        cl.fill_buffer("Surfel tiles clear", *tiles, 0, 0, (VkDeviceSize)tiles_x * tiles_y * sizeof(uint32_t));
        cl.fill_buffer("Surfel ambient clear", *tiles, 0, AMBIENT_OFFSET, AMBIENT_SIZE * sizeof(uint32_t));
        cl.fill_buffer("Surfel need clear", pool, 0, sizeof(uint32_t), 2 * sizeof(uint32_t));
        VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = COMPUTE;
        barrier.dstAccessMask = STORAGE_RW;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress instances;
            VkDeviceAddress transforms;
            VkDeviceAddress entities;
            VkDeviceAddress anchors;
            VkDeviceAddress surfels;
            VkDeviceAddress pool;
            VkDeviceAddress tiles;
            VkDeviceAddress rects;
            uint32_t depth_index;
            uint32_t size[2];
            uint32_t frame;
            uint32_t tiles_x;
            uint32_t tiles_y;
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
        } pc{ camera->device_address, instances->device_address, transforms->device_address, entities->device_address, anchors.device_address, surfels->device_address, pool.device_address, tiles->device_address, rects->device_address, depth->bindless_sampled, { depth->extent.width, depth->extent.height }, frame, tiles_x, tiles_y, irradiance.device_address, moments.device_address };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, update_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel update", CAPACITY / 64);
    };

    scan_pass.name = "SurfelScan";
    scan_pass.category = PASS_CATEGORY_GI;
    scan_pass.never_cull = true;
    scan_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("SurfelTiles", COMPUTE, STORAGE_RW);
    };
    scan_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* tiles = cl.graph->buffer("SurfelTiles");
        if (!tiles) return;
        struct Push {
            VkDeviceAddress tiles;
            uint32_t tile_count;
        } pc{ tiles->device_address, tiles_x * tiles_y };
        cl.dd->command_bind_pipeline(cl.cmd, scan_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel scan", 1);
    };

    fill_pass.name = "SurfelFill";
    fill_pass.category = PASS_CATEGORY_GI;
    fill_pass.never_cull = true;
    fill_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("SurfelRects", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelTiles", COMPUTE, STORAGE_RW);
    };
    fill_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* rects = cl.graph->buffer("SurfelRects");
        if (!tiles || !rects) return;
        struct Push {
            VkDeviceAddress rects;
            VkDeviceAddress tiles;
            uint32_t tiles_x;
        } pc{ rects->device_address, tiles->device_address, tiles_x };
        cl.dd->command_bind_pipeline(cl.cmd, bin_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel fill", CAPACITY / 64);
    };

    grid_count_pass.name = "SurfelGridCount";
    grid_count_pass.category = PASS_CATEGORY_GI;
    grid_count_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelTiles", VK_PIPELINE_STAGE_2_TRANSFER_BIT | COMPUTE, VK_ACCESS_2_TRANSFER_WRITE_BIT | STORAGE_RW);
    };
    grid_count_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        if (!surfels || !tiles) return;
        cl.fill_buffer("Surfel grid clear", *tiles, 0, GRID_OFFSET, (VkDeviceSize)GRID_BUCKETS * sizeof(uint32_t));
        VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = COMPUTE;
        barrier.dstAccessMask = STORAGE_RW;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
        struct Push {
            VkDeviceAddress surfels;
            VkDeviceAddress tiles;
            uint32_t fill;
        } pc{ surfels->device_address, tiles->device_address, 0u };
        cl.dd->command_bind_pipeline(cl.cmd, grid_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel grid count", CAPACITY / 64);
    };

    grid_scan_pass.name = "SurfelGridScan";
    grid_scan_pass.category = PASS_CATEGORY_GI;
    grid_scan_pass.setup = [](RenderGraph::Builder& b) {
        b.write_buffer("SurfelTiles", COMPUTE, STORAGE_RW);
    };
    grid_scan_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* tiles = cl.graph->buffer("SurfelTiles");
        if (!tiles) return;
        struct Push {
            VkDeviceAddress tiles;
            uint32_t tile_count;
        } pc{ tiles->device_address + GRID_OFFSET, GRID_BUCKETS };
        cl.dd->command_bind_pipeline(cl.cmd, scan_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel grid scan", 1);
    };

    grid_fill_pass.name = "SurfelGridFill";
    grid_fill_pass.category = PASS_CATEGORY_GI;
    grid_fill_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelTiles", COMPUTE, STORAGE_RW);
    };
    grid_fill_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        if (!surfels || !tiles) return;
        struct Push {
            VkDeviceAddress surfels;
            VkDeviceAddress tiles;
            uint32_t fill;
        } pc{ surfels->device_address, tiles->device_address, 1u };
        cl.dd->command_bind_pipeline(cl.cmd, grid_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel grid fill", CAPACITY / 64);
    };

    rays_pass.name = "SurfelRays";
    rays_pass.category = PASS_CATEGORY_GI;
    rays_pass.setup = [](RenderGraph::Builder& b) {
        b.create_buffer("SurfelRays", _device_buffer(RAYS_SIZE));
        b.create_buffer("SurfelRayRanges", _device_buffer(RECTS_SIZE));
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelRects", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelIrradiance", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelMoments", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelPool", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelRays", VK_PIPELINE_STAGE_2_TRANSFER_BIT | COMPUTE, VK_ACCESS_2_TRANSFER_WRITE_BIT | STORAGE_RW);
        b.write_buffer("SurfelRayRanges", COMPUTE, STORAGE_RW);
    };
    rays_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* rects = cl.graph->buffer("SurfelRects");
        auto* rays = cl.graph->buffer("SurfelRays");
        auto* ranges = cl.graph->buffer("SurfelRayRanges");
        if (!camera || !surfels || !rects || !rays || !ranges) return;
        cl.fill_buffer("Surfel rays clear", *rays, 0, 0, 16);
        VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = COMPUTE;
        barrier.dstAccessMask = STORAGE_RW;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            VkDeviceAddress rects;
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
            VkDeviceAddress pool;
            VkDeviceAddress rays;
            VkDeviceAddress ranges;
            uint32_t frame;
            float ray_budget;
        } pc{ camera->device_address, surfels->device_address, rects->device_address, irradiance.device_address, moments.device_address, pool.device_address, rays->device_address, ranges->device_address, frame, (pixel_active ? RAY_BUDGET : CACHE_RAY_BUDGET) * std::clamp(ray_budget_scale, 0.125f, 1.0f) };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, rays_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel rays", CAPACITY / 64);
    };

    trace_pass.name = "SurfelTrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        _read_image(b, "G_Depth");
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_image(b, name);
        }
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, STORAGE_READ);
            b.read_buffer("TerrainHeights", COMPUTE, STORAGE_READ);
        }
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelIrradiance", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelRays", COMPUTE, STORAGE_RW);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* terrain = cl.graph->buffer("Terrain");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* rays = cl.graph->buffer("SurfelRays");
        auto* depth = cl.graph->image("G_Depth");
        if (!camera || !light || !geometry || !surfels || !tiles || !rays || !depth) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress direct_light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress surfels;
            VkDeviceAddress irradiance;
            VkDeviceAddress tiles;
            VkDeviceAddress rays;
            uint32_t sampler_index;
            uint32_t size[2];
            uint32_t tiles_x;
            uint32_t tiles_y;
            uint32_t depth_index;
            uint32_t shadow_sampler_index;
            uint32_t cascade_index[3];
            uint32_t frame;
        } pc{ camera->device_address, light->device_address, geometry->device_address, terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, surfels->device_address, irradiance.device_address, tiles->device_address, rays->device_address, cl.dd->default_sampler.bindless_sampler, { depth->extent.width, depth->extent.height }, tiles_x, tiles_y, depth->bindless_sampled, shadow_sampler.bindless_sampler, { UINT32_MAX, UINT32_MAX, UINT32_MAX }, frame };
        for (uint32_t c = 0; c < 3; c++) {
            if (auto* cascade = cl.graph->image(CASCADE_IMAGES[c])) pc.cascade_index[c] = cascade->bindless_sampled;
        }
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel trace", RAY_CAPACITY / 64);
    };

    pixel_pass.name = "SurfelPixelRays";
    pixel_pass.category = PASS_CATEGORY_GI;
    pixel_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_buffer("SurfelPixelAccum", _device_buffer(PIXEL_ACCUM_SIZE));
        if (ray_debug) {
            drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
            ci.name = "Surfel_RayDebug";
            ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
            ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
            b.create_image("Surfel_RayDebug", ci);
            b.write_image("Surfel_RayDebug", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        }
        if (pixel_gi_active) {
            b.create_image("Surfel_PixelGI", _half_image("Surfel_PixelGI"));
            b.write_image("Surfel_PixelGI", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
            _read_image(b, "G_Normal");
        }
        _read_image(b, "G_Depth");
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) _read_image(b, name);
        }
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, STORAGE_READ);
            b.read_buffer("TerrainHeights", COMPUTE, STORAGE_READ);
        }
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelIrradiance", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelPixelAccum", VK_PIPELINE_STAGE_2_TRANSFER_BIT | COMPUTE, VK_ACCESS_2_TRANSFER_WRITE_BIT | STORAGE_RW);
    };
    pixel_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* terrain = cl.graph->buffer("Terrain");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* accum = cl.graph->buffer("SurfelPixelAccum");
        auto* depth = cl.graph->image("G_Depth");
        if (!camera || !light || !geometry || !surfels || !tiles || !accum || !depth) return;
        cl.fill_buffer("Surfel pixel accum clear", *accum, 0, 0, PIXEL_ACCUM_SIZE);
        VkMemoryBarrier2 barrier{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
        barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
        barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        barrier.dstStageMask = COMPUTE;
        barrier.dstAccessMask = STORAGE_RW;
        VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers = &barrier;
        vkCmdPipelineBarrier2(cl.cmd, &dep);
        const uint32_t stride_x = std::clamp(pixel_stride_x, 1u, 8u);
        const uint32_t stride_y = std::clamp(pixel_stride_y, 1u, 8u);
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress direct_light;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            VkDeviceAddress surfels;
            VkDeviceAddress irradiance;
            VkDeviceAddress tiles;
            VkDeviceAddress accum;
            uint32_t sampler_index;
            uint32_t size;
            uint32_t tile_dims;
            uint32_t depth_index;
            uint32_t shadow_sampler_index;
            uint32_t cascade_index[3];
            uint32_t surface_debug;
            uint32_t frame_flags;
            uint32_t gi_normal;
        } pc{ camera->device_address, light->device_address, geometry->device_address, terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, surfels->device_address, irradiance.device_address, tiles->device_address, accum->device_address, cl.dd->default_sampler.bindless_sampler, depth->extent.width | (depth->extent.height << 16), tiles_x | (tiles_y << 16), depth->bindless_sampled, shadow_sampler.bindless_sampler, { UINT32_MAX, UINT32_MAX, UINT32_MAX }, UINT32_MAX, (frame << 9) | (stride_y << 4) | stride_x, UINT32_MAX };
        uint32_t surface_index = 0xFFFFu;
        uint32_t debug_slot = 0xFFFFu;
        uint32_t gi_slot = 0xFFFFu;
        uint32_t normal_index = 0xFFFFu;
        if (auto* ray_image = ray_debug ? cl.graph->image("Surfel_RayDebug") : nullptr) debug_slot = ray_image->bindless_storage;
        for (uint32_t c = 0; c < 3; c++) {
            if (auto* cascade = cl.graph->image(CASCADE_IMAGES[c])) pc.cascade_index[c] = cascade->bindless_sampled;
        }
        if (auto* surface = cl.graph->image("G_Surface")) surface_index = surface->bindless_sampled;
        auto* pixel_gi_image = pixel_gi_active ? cl.graph->image("Surfel_PixelGI") : nullptr;
        auto* normal = pixel_gi_active ? cl.graph->image("G_Normal") : nullptr;
        if (pixel_gi_image && normal) {
            gi_slot = pixel_gi_image->bindless_storage;
            normal_index = normal->bindless_sampled;
        }
        pc.surface_debug = (surface_index & 0xFFFFu) | (debug_slot << 16);
        pc.gi_normal = (gi_slot & 0xFFFFu) | (normal_index << 16);
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        const uint32_t cells_x = (depth->extent.width + stride_x - 1) / stride_x;
        const uint32_t cells_y = (depth->extent.height + stride_y - 1) / stride_y;
        cl.dd->command_bind_pipeline(cl.cmd, pixel_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel pixel rays", (cells_x + 7) / 8, (cells_y + 7) / 8);
    };

    integrate_pass.name = "SurfelIntegrate";
    integrate_pass.category = PASS_CATEGORY_GI;
    integrate_pass.never_cull = true;
    integrate_pass.setup = [this](RenderGraph::Builder& b) {
        if (pixel_active) b.read_buffer("SurfelPixelAccum", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelRays", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelRayRanges", COMPUTE, STORAGE_READ);
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelIrradiance", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelMoments", COMPUTE, STORAGE_RW);
    };
    integrate_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* rays = cl.graph->buffer("SurfelRays");
        auto* ranges = cl.graph->buffer("SurfelRayRanges");
        auto* surfels = cl.graph->buffer("Surfels");
        if (!rays || !ranges || !surfels) return;
        struct Push {
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
            VkDeviceAddress rays;
            VkDeviceAddress ranges;
            VkDeviceAddress pixels;
            VkDeviceAddress surfels;
            uint32_t pixel_enabled;
            float history_frames;
            uint32_t frame;
        } pc{ irradiance.device_address, moments.device_address, rays->device_address, ranges->device_address, 0, surfels->device_address, 0u, (pixel_active ? FADE_SECONDS : CACHE_FADE_SECONDS) / frame_seconds, frame };
        if (auto* pixels = pixel_active ? cl.graph->buffer("SurfelPixelAccum") : nullptr) {
            pc.pixels = pixels->device_address;
            pc.pixel_enabled = 1u;
        }
        cl.dd->command_bind_pipeline(cl.cmd, integrate_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel integrate", CAPACITY / 64);
    };

    RenderGraph::Pass& spawn = spawn_pass;
    spawn.name = "SurfelSpawn";
    spawn.category = PASS_CATEGORY_GI;
    spawn.never_cull = true;
    spawn.setup = [](RenderGraph::Builder& b) {
        _read_image(b, "G_Depth");
        _read_image(b, "G_Normal");
        _read_image(b, "G_Visibility");
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Instances", COMPUTE, STORAGE_READ);
        b.read_buffer("Transforms", COMPUTE, STORAGE_READ);
        b.read_buffer("ClusterRefs", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelAnchors", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelPool", COMPUTE, STORAGE_RW);
        b.write_buffer("Surfels", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelIrradiance", COMPUTE, STORAGE_RW);
        b.write_buffer("SurfelMoments", COMPUTE, STORAGE_RW);
    };
    spawn.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* vis = cl.graph->image("G_Visibility");
        auto* camera = cl.graph->buffer("Camera");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* instances = cl.graph->buffer("Instances");
        auto* transforms = cl.graph->buffer("Transforms");
        auto* refs = cl.graph->buffer("ClusterRefs");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        if (!depth || !normal || !vis || !camera || !geometry || !instances || !transforms || !refs || !surfels || !tiles) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress geometry;
            VkDeviceAddress instances;
            VkDeviceAddress transforms;
            VkDeviceAddress cluster_refs;
            VkDeviceAddress anchors;
            VkDeviceAddress surfels;
            VkDeviceAddress pool;
            VkDeviceAddress tiles;
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t vis_index;
            uint32_t size[2];
            uint32_t tiles_x;
            uint32_t tiles_y;
            uint32_t frame;
            uint32_t surface_index;
        } pc{ camera->device_address, geometry->device_address, instances->device_address, transforms->device_address, refs->device_address, anchors.device_address, surfels->device_address, pool.device_address, tiles->device_address, irradiance.device_address, moments.device_address, depth->bindless_sampled, normal->bindless_sampled, vis->bindless_sampled, { depth->extent.width, depth->extent.height }, tiles_x, tiles_y, frame, UINT32_MAX };
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, spawn_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel spawn", tiles_x, tiles_y);
    };

    share_pass.name = "SurfelShare";
    share_pass.category = PASS_CATEGORY_GI;
    share_pass.setup = [](RenderGraph::Builder& b) {
        b.create_buffer("SurfelShared", _device_buffer(IRRADIANCE_SIZE));
        _read_image(b, "G_Depth");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelRects", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelIrradiance", COMPUTE, STORAGE_READ);
        b.write_buffer("SurfelShared", COMPUTE, STORAGE_RW);
    };
    share_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* camera = cl.graph->buffer("Camera");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* rects = cl.graph->buffer("SurfelRects");
        auto* shared = cl.graph->buffer("SurfelShared");
        if (!depth || !camera || !surfels || !tiles || !rects || !shared) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            VkDeviceAddress irradiance;
            VkDeviceAddress shared;
            VkDeviceAddress tiles;
            VkDeviceAddress rects;
            uint32_t size[2];
            uint32_t tiles_x;
            uint32_t tiles_y;
            uint32_t depth_index;
            uint32_t cache_only;
        } pc{ camera->device_address, surfels->device_address, irradiance.device_address, shared->device_address, tiles->device_address, rects->device_address, { depth->extent.width, depth->extent.height }, tiles_x, tiles_y, depth->bindless_sampled, pixel_active ? 0u : 1u };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, share_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel share", CAPACITY / 64);
    };

    resolve_pass.name = "SurfelResolve";
    resolve_pass.category = PASS_CATEGORY_GI;
    resolve_pass.setup = [this](RenderGraph::Builder& b) {
        const char* out_name = denoise ? "Surfel_GIRaw" : "Surfel_GI";
        b.create_image(out_name, _half_image(out_name));
        for (const char* name : { "G_Depth", "G_Normal" }) _read_image(b, name);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelShared", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelMoments", COMPUTE, STORAGE_READ);
        b.write_image(out_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    resolve_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image(denoise ? "Surfel_GIRaw" : "Surfel_GI");
        auto* camera = cl.graph->buffer("Camera");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* shared = cl.graph->buffer("SurfelShared");
        if (!depth || !normal || !out || !camera || !surfels || !tiles || !shared) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            VkDeviceAddress tiles;
            VkDeviceAddress irradiance;
            VkDeviceAddress moments;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t out_slot;
            uint32_t size[2];
            uint32_t half_size[2];
            uint32_t tiles_x;
            uint32_t tile_count;
        } pc{ camera->device_address, surfels->device_address, tiles->device_address, shared->device_address, moments.device_address, depth->bindless_sampled, normal->bindless_sampled, UINT32_MAX, out->bindless_storage, { depth->extent.width, depth->extent.height }, { out->extent.width, out->extent.height }, tiles_x, tiles_x * tiles_y };
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, resolve_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel resolve", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };

    gi_temporal_pass.name = "SurfelGiTemporal";
    gi_temporal_pass.category = PASS_CATEGORY_GI;
    gi_temporal_pass.setup = [this](RenderGraph::Builder& b) {
        for (const char* name : { "Surfel_GIRaw", "G_Depth", "G_Motion", "G_Normal", GI_HISTORY_NAMES[1], GI_POSITION_NAMES[1] }) _read_image(b, name);
        if (pixel_gi_active) _read_image(b, "Surfel_PixelGI");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.write_image(GI_HISTORY_NAMES[0], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        b.write_image(GI_POSITION_NAMES[0], VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    gi_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* raw = cl.graph->image("Surfel_GIRaw");
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* normal = cl.graph->image("G_Normal");
        auto* prev_history = cl.graph->image(GI_HISTORY_NAMES[1]);
        auto* prev_position = cl.graph->image(GI_POSITION_NAMES[1]);
        auto* history = cl.graph->image(GI_HISTORY_NAMES[0]);
        auto* position = cl.graph->image(GI_POSITION_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!raw || !depth || !motion || !normal || !prev_history || !prev_position || !history || !position || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t raw_index;
            uint32_t depth_index;
            uint32_t motion_index;
            uint32_t normal_index;
            uint32_t prev_history_index;
            uint32_t prev_position_index;
            uint32_t history_slot;
            uint32_t position_slot;
            uint32_t history_valid;
            uint32_t size[2];
            uint32_t half_size[2];
            float frames_max;
            uint32_t pixel_index;
        } pc{ camera->device_address, raw->bindless_sampled, depth->bindless_sampled, motion->bindless_sampled, normal->bindless_sampled, prev_history->bindless_sampled, prev_position->bindless_sampled, history->bindless_storage, position->bindless_storage, (gi_valid && ctx->frame->hiz_history_valid) ? 1u : 0u, { depth->extent.width, depth->extent.height }, { std::min(raw->extent.width, history->extent.width), std::min(raw->extent.height, history->extent.height) }, GI_FRAMES_MAX, UINT32_MAX };
        if (pixel_gi_active) pc.frames_max = std::clamp(GI_FRAMES_MAX / std::sqrt(_pixel_ray_density()), GI_FRAMES_MAX, PIXEL_GI_FRAMES_MAX);
        if (auto* pixels = pixel_gi_active ? cl.graph->image("Surfel_PixelGI") : nullptr) {
            pc.pixel_index = pixels->bindless_sampled;
            pc.half_size[0] = std::min(pc.half_size[0], pixels->extent.width);
            pc.half_size[1] = std::min(pc.half_size[1], pixels->extent.height);
        }
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, gi_temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel GI temporal", (pc.half_size[0] + 7) / 8, (pc.half_size[1] + 7) / 8);
        gi_written = true;
    };

    for (uint32_t i = 0; i < GI_FILTER_PASSES; i++) {
        RenderGraph::Pass& pass = gi_filter_passes[i];
        pass.name = std::string("SurfelGiFilter") + std::to_string(i);
        pass.category = PASS_CATEGORY_GI;
        pass.setup = [this, i](RenderGraph::Builder& b) {
            const char* out_name = _gi_filter_out(i, gi_filter_active);
            b.create_image(out_name, _half_image(out_name));
            for (const char* name : { _gi_filter_in(i), "Surfel_GIRaw", GI_POSITION_NAMES[0] }) _read_image(b, name);
            b.write_image(out_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
        };
        pass.execute = [this, i](RenderGraph::CommandList& cl) {
            const uint32_t count = gi_filter_active;
            auto* in = cl.graph->image(_gi_filter_in(i));
            auto* raw = cl.graph->image("Surfel_GIRaw");
            auto* position = cl.graph->image(GI_POSITION_NAMES[0]);
            auto* out = cl.graph->image(_gi_filter_out(i, count));
            if (!in || !raw || !position || !out) return;
            struct Push {
                uint32_t in_index;
                uint32_t raw_index;
                uint32_t position_index;
                uint32_t out_slot;
                uint32_t step;
                uint32_t final_pass;
                uint32_t half_size[2];
                float ray_density;
            } pc{ in->bindless_sampled, raw->bindless_sampled, position->bindless_sampled, out->bindless_storage, GI_FILTER_STEPS[count - 1][i], i + 1 == count ? 1u : 0u, { std::min({ in->extent.width, raw->extent.width, out->extent.width, position->extent.width }), std::min({ in->extent.height, raw->extent.height, out->extent.height, position->extent.height }) }, pixel_gi_active ? _pixel_ray_density() : 0.0f };
            static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
            cl.dd->command_bind_pipeline(cl.cmd, gi_filter_pipe);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("Surfel GI filter", (pc.half_size[0] + 7) / 8, (pc.half_size[1] + 7) / 8);
        };
    }

    debug_pass.name = "SurfelDebug";
    debug_pass.category = PASS_CATEGORY_GI;
    debug_pass.setup = [this](RenderGraph::Builder& b) {
        if (pixel_active) b.read_buffer("SurfelPixelAccum", COMPUTE, STORAGE_READ);
        if (trace_active) b.read_buffer("SurfelRayRanges", COMPUTE, STORAGE_READ);
        if (ray_debug) _read_image(b, "Surfel_RayDebug");
        b.read_buffer("SurfelMoments", COMPUTE, STORAGE_READ);
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "Surfel_Debug";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("Surfel_Debug", ci);
        for (const char* name : { "G_Depth", "G_Normal" }) _read_image(b, name);
        if (b.graph->image_resource("G_Surface")) _read_image(b, "G_Surface");
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Surfels", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelTiles", COMPUTE, STORAGE_READ);
        b.read_buffer("SurfelShared", COMPUTE, STORAGE_READ);
        if (b.graph->image_resource("Surfel_GI")) _read_image(b, "Surfel_GI");
        if (denoise && ctx->frame && ctx->frame->surfel_view == VIEW_RTGI_TEMPORAL) _read_image(b, GI_HISTORY_NAMES[0]);
        b.write_image("Surfel_Debug", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    debug_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* out = cl.graph->image("Surfel_Debug");
        auto* camera = cl.graph->buffer("Camera");
        auto* surfels = cl.graph->buffer("Surfels");
        auto* tiles = cl.graph->buffer("SurfelTiles");
        auto* shared = cl.graph->buffer("SurfelShared");
        if (!depth || !normal || !out || !camera || !surfels || !tiles || !shared) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress surfels;
            VkDeviceAddress tiles;
            VkDeviceAddress irradiance;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t size[2];
            uint32_t tiles_x;
            uint32_t tile_count;
            uint32_t mode;
            uint32_t surface_index;
            uint32_t gi_index;
            VkDeviceAddress pixels;
            VkDeviceAddress ranges;
            VkDeviceAddress moments;
            uint32_t ray_debug_index;
            uint32_t pixel_enabled;
            uint32_t trace_enabled;
        } pc{ camera->device_address, surfels->device_address, tiles->device_address, shared->device_address, depth->bindless_sampled, normal->bindless_sampled, out->bindless_storage, { std::min(depth->extent.width, out->extent.width), std::min(depth->extent.height, out->extent.height) }, tiles_x, tiles_x * tiles_y, ctx->frame ? ctx->frame->surfel_view : 1u, UINT32_MAX, UINT32_MAX, 0, 0, moments.device_address, UINT32_MAX, 0u, 0u };
        if (auto* pixels = pixel_active ? cl.graph->buffer("SurfelPixelAccum") : nullptr) {
            pc.pixels = pixels->device_address;
            pc.pixel_enabled = 1u;
        }
        if (auto* ranges = trace_active ? cl.graph->buffer("SurfelRayRanges") : nullptr) {
            pc.ranges = ranges->device_address;
            pc.trace_enabled = 1u;
        }
        if (auto* ray_image = ray_debug ? cl.graph->image("Surfel_RayDebug") : nullptr) pc.ray_debug_index = ray_image->bindless_sampled;
        if (auto* gi = cl.graph->image("Surfel_GI")) pc.gi_index = gi->bindless_sampled;
        if (pc.mode == VIEW_RTGI_TEMPORAL) {
            auto* history = denoise ? cl.graph->image(GI_HISTORY_NAMES[0]) : nullptr;
            pc.gi_index = history ? history->bindless_sampled : UINT32_MAX;
        }
        if (auto* surface = cl.graph->image("G_Surface")) pc.surface_index = surface->bindless_sampled;
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, debug_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Surfel debug", (pc.size[0] + TILE - 1) / TILE, (pc.size[1] + TILE - 1) / TILE);
    };
}

bool SurfelFeature::_upload_entities(uint32_t p_slot)
{
    const FrameData& f = *ctx->frame;
    const StaticInstances& st = f.static_insts;
    if (static_version != st.version) {
        entity_table.clear();
        dynamic_entities.clear();
        for (uint32_t i = 0; i < (uint32_t)st.instances.size(); i++) {
            const uint32_t e = st.instances[i].entity_id;
            if (e >= entity_table.size()) entity_table.resize(e + 1, NONE);
            entity_table[e] = i;
        }
        static_version = st.version;
    }
    for (uint32_t e : dynamic_entities) entity_table[e] = NONE;
    dynamic_entities.clear();
    const uint32_t base = (uint32_t)st.instances.size();
    for (uint32_t j = 0; j < (uint32_t)f.instances_scratch.size(); j++) {
        const uint32_t e = f.instances_scratch[j].entity_id;
        if (e >= entity_table.size()) entity_table.resize(e + 1, NONE);
        entity_table[e] = base + j;
        dynamic_entities.push_back(e);
    }

    if (entity_buffers.size() < ctx->graph->frame_count) entity_buffers.resize(ctx->graph->frame_count);
    drivers::DeviceDriverVulkan::Buffer& buf = entity_buffers[p_slot];
    const VkDeviceSize bytes = (entity_table.size() + 1) * sizeof(uint32_t);
    if (!buf.buffer || buf.size < bytes) {
        if (buf.buffer) ctx->dd->buffer_free(buf);
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = std::max<VkDeviceSize>(4096, std::bit_ceil(bytes));
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ci.device_local = false;
        ci.host_visible = true;
        ci.name = "SurfelEntities";
        buf = ctx->dd->buffer_create(ci);
        if (!buf.buffer) return false;
    }
    const uint32_t count = (uint32_t)entity_table.size();
    std::memcpy(buf.mapped, &count, sizeof(count));
    if (count != 0) std::memcpy((uint8_t*)buf.mapped + sizeof(count), entity_table.data(), count * sizeof(uint32_t));
    ctx->dd->buffer_flush(buf, 0, bytes);
    return true;
}

Error SurfelFeature::create_resources()
{
    anchors = ctx->dd->buffer_create(_device_buffer(ANCHORS_SIZE, "SurfelAnchors"));
    LUMEN_ERR_FAIL_COND_V(!anchors.buffer, Error::FAILED);
    pool = ctx->dd->buffer_create(_device_buffer(POOL_SIZE, "SurfelPool"));
    LUMEN_ERR_FAIL_COND_V(!pool.buffer, Error::FAILED);
    irradiance = ctx->dd->buffer_create(_device_buffer(IRRADIANCE_SIZE, "SurfelIrradiance"));
    LUMEN_ERR_FAIL_COND_V(!irradiance.buffer, Error::FAILED);
    moments = ctx->dd->buffer_create(_device_buffer(MOMENTS_SIZE, "SurfelMoments"));
    LUMEN_ERR_FAIL_COND_V(!moments.buffer, Error::FAILED);
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_ci.compare = true;
    sampler_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_ci.name = "surfel_shadow";
    shadow_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    reset = true;
    _create_passes();
    return Error::OK;
}

Error SurfelFeature::create_pipelines()
{
    init_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_INIT_COMP", "lighting/surfel_init.comp");
    update_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_UPDATE_COMP", "lighting/surfel_update.comp");
    spawn_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SPAWN_COMP", "lighting/surfel_spawn.comp");
    bin_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_BIN_COMP", "lighting/surfel_bin.comp");
    scan_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SCAN_COMP", "lighting/surfel_scan.comp");
    grid_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_GRID_COMP", "lighting/surfel_grid.comp");
    debug_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_DEBUG_COMP", "lighting/surfel_debug.comp");
    trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_TRACE_COMP", "lighting/surfel_trace.comp");
    rays_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_RAYS_COMP", "lighting/surfel_rays.comp");
    pixel_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_PIXEL_COMP", "lighting/surfel_pixel.comp");
    integrate_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_INTEGRATE_COMP", "lighting/surfel_integrate.comp");
    resolve_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_RESOLVE_COMP", "lighting/surfel_resolve.comp");
    share_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_SHARE_COMP", "lighting/surfel_share.comp");
    gi_temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_GI_TEMPORAL_COMP", "lighting/surfel_gi_temporal.comp");
    gi_filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_SURFEL_GI_FILTER_COMP", "lighting/surfel_gi_filter.comp");
    return Error::OK;
}

void SurfelFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &init_pipe, &update_pipe, &spawn_pipe, &bin_pipe, &scan_pipe, &grid_pipe, &debug_pipe, &trace_pipe, &resolve_pipe, &share_pipe, &rays_pipe, &integrate_pipe, &pixel_pipe, &gi_temporal_pipe, &gi_filter_pipe }) {
        if (p->pipeline) ctx->dd->pipeline_free(*p);
        *p = {};
    }
    for (drivers::DeviceDriverVulkan::Buffer* b : { &anchors, &pool, &irradiance, &moments }) {
        if (b->buffer) ctx->dd->buffer_free(*b);
        *b = {};
    }
    if (shadow_sampler.sampler) ctx->dd->sampler_free(shadow_sampler);
    shadow_sampler = {};
    for (drivers::DeviceDriverVulkan::Buffer& b : entity_buffers) {
        if (b.buffer) ctx->dd->buffer_free(b);
    }
    _collect(0, true);
    for (uint32_t i = 0; i < 2; i++) {
        for (drivers::DeviceDriverVulkan::Image* img : { &gi_history[i], &gi_position[i] }) {
            if (img->image) ctx->dd->image_free(*img);
            *img = {};
        }
    }
    gi_written = gi_valid = false;
    entity_buffers.clear();
    entity_table.clear();
    dynamic_entities.clear();
    static_version = UINT64_MAX;
}

void SurfelFeature::build(RenderGraph& g)
{
    const FrameData* f = ctx->frame;
    if (!f || !f->lit || f->dev || g.width == 0 || g.height == 0) return;
    if (!anchors.buffer || !pool.buffer || !irradiance.buffer || !moments.buffer) return;
    for (const char* name : { "G_Depth", "G_Normal", "G_Visibility" }) {
        if (!g.image_resource(name)) return;
    }
    for (const char* name : { "Camera", "Geometry", "Instances", "Transforms", "ClusterRefs" }) {
        if (!g.buffer_resource(name)) return;
    }
    if (!init_pipe.pipeline || !update_pipe.pipeline || !spawn_pipe.pipeline || !bin_pipe.pipeline || !scan_pipe.pipeline || !grid_pipe.pipeline || !debug_pipe.pipeline || !trace_pipe.pipeline || !resolve_pipe.pipeline || !share_pipe.pipeline || !rays_pipe.pipeline || !integrate_pipe.pipeline || !pixel_pipe.pipeline) return;
    if (!_upload_entities(g.current_frame)) return;
    const auto now = std::chrono::steady_clock::now();
    if (frame_clock_valid) frame_seconds = std::clamp(std::chrono::duration<float>(now - frame_clock).count(), FRAME_SECONDS_MIN, FRAME_SECONDS_MAX);
    frame_clock = now;
    frame_clock_valid = true;
    tiles_x = (g.width + TILE - 1) / TILE;
    tiles_y = std::min((g.height + TILE - 1) / TILE, MAX_TILES / tiles_x);
    frame++;

    g.import_buffer("SurfelAnchors", &anchors, COMPUTE, STORAGE_RW);
    g.import_buffer("SurfelPool", &pool, COMPUTE, STORAGE_RW);
    g.import_buffer("SurfelIrradiance", &irradiance, COMPUTE, STORAGE_RW);
    g.import_buffer("SurfelMoments", &moments, COMPUTE, STORAGE_RW);
    pixel_active = false;
    pixel_gi_active = false;
    trace_active = false;
    ray_debug = false;
    _collect(g.epoch, false);
    denoise = g.image_resource("G_Motion") && gi_temporal_pipe.pipeline && gi_filter_pipe.pipeline;
    if (denoise) {
        _gi_histories_fit(g);
        denoise = gi_history[0].image && gi_position[0].image;
    }
    g.import_buffer("SurfelEntities", &entity_buffers[g.current_frame], COMPUTE, STORAGE_READ);
    if (reset) {
        g.add(&init_pass);
        reset = false;
    }
    g.add(&update_pass);
    g.add(&scan_pass);
    g.add(&fill_pass);
    if (g.buffer_resource("DirectLight")) {
        trace_active = true;
        g.add(&grid_count_pass);
        g.add(&grid_scan_pass);
        g.add(&grid_fill_pass);
        g.add(&rays_pass);
        g.add(&trace_pass);
        pixel_active = pixel_rays;
        pixel_gi_active = pixel_active && denoise;
        ray_debug = pixel_active && f->surfel_view == VIEW_RTGI_RAYS;
        if (pixel_active) g.add(&pixel_pass);
        g.add(&integrate_pass);
    }
    g.add(&spawn_pass);
    g.add(&share_pass);
    gi_valid = denoise && gi_written;
    gi_written = false;
    g.add(&resolve_pass);
    if (denoise) {
        gi_parity ^= 1u;
        for (uint32_t i = 0; i < 2; i++) {
            const uint32_t slot = gi_parity ^ i;
            g.import_image(GI_HISTORY_NAMES[i], &gi_history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
            g.import_image(GI_POSITION_NAMES[i], &gi_position[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        }
        g.add(&gi_temporal_pass);
        gi_filter_active = std::clamp(gi_filter_count, 1u, GI_FILTER_PASSES);
        for (uint32_t i = 0; i < gi_filter_active; i++) g.add(&gi_filter_passes[i]);
    }
    if (f->surfel_view) g.add(&debug_pass);
}

float SurfelFeature::_pixel_ray_density() const
{
    const uint32_t sx = std::clamp(pixel_stride_x, 1u, 8u);
    const uint32_t sy = std::clamp(pixel_stride_y, 1u, 8u);
    return std::min(4.0f / (float)(sx * sy), 1.0f);
}

void SurfelFeature::_gi_histories_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + 1) / 2;
    const uint32_t h = (g.height + 1) / 2;
    if (gi_history[0].image && gi_history[0].extent.width == w && gi_history[0].extent.height == h) return;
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
        make(gi_history[i], "surfel_gi_history", VK_FORMAT_R16G16B16A16_SFLOAT);
        make(gi_position[i], "surfel_gi_position", VK_FORMAT_R32G32B32A32_SFLOAT);
    }
    gi_written = gi_valid = false;
}

void SurfelFeature::_collect(uint64_t p_epoch, bool p_all)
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

}
