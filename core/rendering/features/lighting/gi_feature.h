#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace lumen {

using namespace glm;

struct GlobalSdfFeature;
struct ScreenSpaceFeature;

struct GiFeature : Feature
{
    static constexpr uint32_t CACHE_CAPACITY = 1u << 19;
    static constexpr float CACHE_BASE_CELL = 0.25f;
    static constexpr float CACHE_LOD_SCALE = 0.03f;
    static constexpr uint32_t CACHE_STALE_FRAMES = 240;
    static constexpr uint32_t CELL_RAY_BUDGET = 32768;
    static constexpr uint32_t CELL_GROUP = 64;
    static constexpr uint32_t DISCOVER_RAYS = 2048;
    static constexpr uint32_t MAX_WAKE = 16;
    static constexpr float WAKE_RADIUS = 8.0f;
    static constexpr VkDeviceSize CELL_LIST_OFFSET = 32;

    enum PixelRays : uint32_t { PIXEL_RAYS_OFF, PIXEL_RAYS_1, PIXEL_RAYS_1_4, PIXEL_RAYS_1_8, PIXEL_RAYS_1_16, PIXEL_RAYS_1_64, PIXEL_RAYS_COUNT };
    struct PixelRaysMode {
        uint32_t block_x;
        uint32_t block_y;
        uint32_t rays;
        uint32_t frames;
        uint32_t frames_changing;
    };
    static constexpr PixelRaysMode PIXEL_RAYS_MODES[PIXEL_RAYS_COUNT] = { { 0, 0, 0, 4, 2 }, { 1, 1, 4, 16, 3 }, { 1, 1, 1, 24, 4 }, { 2, 1, 1, 48, 5 }, { 2, 2, 1, 96, 6 }, { 4, 4, 1, 192, 8 } };

    struct CacheGpu {
        uint64_t checksums;
        uint64_t accum;
        uint64_t entries;
        uint64_t anchors;
        uint64_t cells;
        vec4 camera;
        uint32_t mask;
        uint32_t frame;
        uint32_t stale_frames;
        uint32_t cell_budget;
        float base_cell;
        float lod_scale;
        float wake_radius;
        uint32_t wake_count;
        vec4 wake_min[MAX_WAKE];
        vec4 wake_max[MAX_WAKE];
    };
    static_assert(sizeof(CacheGpu) == 600, "CacheGpu must match RadianceCache");

    RenderGraph::Pass clear_pass;
    RenderGraph::Pass cell_trace_pass;
    RenderGraph::Pass discover_pass;
    RenderGraph::Pass pixel_trace_pass;
    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass args_pass;
    RenderGraph::Pass temporal_pass;
    static constexpr uint32_t FILTER_PASSES = 3;
    RenderGraph::Pass filter_pass[FILTER_PASSES];
    RenderGraph::Pass debug_pass;
    drivers::DeviceDriverVulkan::Pipeline cell_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline discover_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline args_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Pipeline debug_pipe;
    drivers::DeviceDriverVulkan::Image gi_history[2];
    drivers::DeviceDriverVulkan::Image gi_moments[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;
    drivers::DeviceDriverVulkan::Sampler point_sampler;
    drivers::DeviceDriverVulkan::Buffer cache;
    drivers::DeviceDriverVulkan::Buffer cells;
    std::vector<drivers::DeviceDriverVulkan::Buffer> headers;
    VkDeviceSize accum_offset = 0;
    VkDeviceSize entries_offset = 0;
    VkDeviceSize anchors_offset = 0;
    const GlobalSdfFeature* sdf = nullptr;
    const ScreenSpaceFeature* screen_space = nullptr;
    uint32_t gi_parity = 0;
    bool gi_written = false;
    bool gi_valid = false;
    bool cleared = false;
    uint32_t slot = 0;
    uint32_t frame = 0;
    uint32_t view = 0;
    uint32_t pixel_rays = PIXEL_RAYS_1_16;
    uint32_t pixel_rays_frame = PIXEL_RAYS_1_16;

    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);
    VkDeviceAddress _header_address() const { return slot < headers.size() ? headers[slot].device_address : 0; }

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
