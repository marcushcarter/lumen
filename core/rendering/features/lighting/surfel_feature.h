#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <chrono>
#include <utility>
#include <vector>

namespace lumen {

struct SurfelFeature : Feature
{
    static constexpr uint32_t CAPACITY = 32768;
    static constexpr uint32_t TILE = 16;
    static constexpr uint32_t TILE_SLOTS = 1048576;
    static constexpr uint32_t MAX_TILES = 32768;
    static constexpr uint32_t SURFEL_BYTES = 32;
    static constexpr uint32_t ANCHOR_BYTES = 64;
    static constexpr uint32_t NONE = 0xFFFFFFFFu;
    static constexpr VkDeviceSize SURFELS_SIZE = (VkDeviceSize)CAPACITY * SURFEL_BYTES;
    static constexpr VkDeviceSize ANCHORS_SIZE = (VkDeviceSize)CAPACITY * ANCHOR_BYTES;
    static constexpr VkDeviceSize POOL_SIZE = (VkDeviceSize)(CAPACITY + 4) * sizeof(uint32_t);
    static constexpr VkDeviceSize IRRADIANCE_SIZE = (VkDeviceSize)CAPACITY * 16;
    static constexpr uint32_t RAY_CAPACITY = 16384;
    static constexpr float RAY_BUDGET = 4096.0f;
    static constexpr float CACHE_RAY_BUDGET = 8192.0f;
    static constexpr float GI_FRAMES_MAX = 16.0f;
    static constexpr float PIXEL_GI_FRAMES_MAX = 32.0f;
    static constexpr uint32_t GI_FILTER_PASSES = 4;
    static constexpr VkDeviceSize RAYS_SIZE = 16 + (VkDeviceSize)RAY_CAPACITY * (sizeof(uint32_t) + 16);
    static constexpr VkDeviceSize PIXEL_ACCUM_SIZE = (VkDeviceSize)CAPACITY * 9 * sizeof(uint32_t);
    static constexpr VkDeviceSize MOMENTS_SIZE = IRRADIANCE_SIZE * 2;
    static constexpr uint32_t VIEW_RTGI_RAYS = 5;
    static constexpr uint32_t VIEW_RTGI_TEMPORAL = 9;
    static constexpr VkDeviceSize RECTS_SIZE = (VkDeviceSize)CAPACITY * sizeof(uint32_t);
    static constexpr uint32_t AMBIENT_SIZE = 24;
    static constexpr VkDeviceSize AMBIENT_OFFSET = ((VkDeviceSize)MAX_TILES * 2 + TILE_SLOTS) * sizeof(uint32_t);
    static constexpr uint32_t GRID_BUCKETS = MAX_TILES;
    static constexpr uint32_t GRID_SLOTS = CAPACITY * 8;
    static constexpr VkDeviceSize GRID_OFFSET = AMBIENT_OFFSET + AMBIENT_SIZE * sizeof(uint32_t);
    static constexpr VkDeviceSize TILES_SIZE = GRID_OFFSET + ((VkDeviceSize)GRID_BUCKETS * 2 + GRID_SLOTS) * sizeof(uint32_t);

    RenderGraph::Pass init_pass;
    RenderGraph::Pass update_pass;
    RenderGraph::Pass scan_pass;
    RenderGraph::Pass fill_pass;
    RenderGraph::Pass grid_count_pass;
    RenderGraph::Pass grid_scan_pass;
    RenderGraph::Pass grid_fill_pass;
    RenderGraph::Pass rays_pass;
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass pixel_pass;
    RenderGraph::Pass integrate_pass;
    RenderGraph::Pass spawn_pass;
    RenderGraph::Pass share_pass;
    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass debug_pass;
    RenderGraph::Pass gi_temporal_pass;
    RenderGraph::Pass gi_filter_passes[GI_FILTER_PASSES];
    drivers::DeviceDriverVulkan::Pipeline init_pipe;
    drivers::DeviceDriverVulkan::Pipeline update_pipe;
    drivers::DeviceDriverVulkan::Pipeline spawn_pipe;
    drivers::DeviceDriverVulkan::Pipeline bin_pipe;
    drivers::DeviceDriverVulkan::Pipeline scan_pipe;
    drivers::DeviceDriverVulkan::Pipeline grid_pipe;
    drivers::DeviceDriverVulkan::Pipeline debug_pipe;
    drivers::DeviceDriverVulkan::Pipeline rays_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_pipe;
    drivers::DeviceDriverVulkan::Pipeline integrate_pipe;
    drivers::DeviceDriverVulkan::Pipeline share_pipe;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline gi_temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline gi_filter_pipe;
    drivers::DeviceDriverVulkan::Image gi_history[2];
    drivers::DeviceDriverVulkan::Image gi_position[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t gi_parity = 0;
    bool gi_written = false;
    bool gi_valid = false;
    bool denoise = false;
    drivers::DeviceDriverVulkan::Buffer anchors;
    drivers::DeviceDriverVulkan::Buffer pool;
    drivers::DeviceDriverVulkan::Buffer irradiance;
    drivers::DeviceDriverVulkan::Buffer moments;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;
    std::vector<drivers::DeviceDriverVulkan::Buffer> entity_buffers;
    std::vector<uint32_t> entity_table;
    std::vector<uint32_t> dynamic_entities;
    uint64_t static_version = UINT64_MAX;
    uint32_t frame = 0;
    uint32_t tiles_x = 0;
    static constexpr float FADE_SECONDS = 0.5f;
    static constexpr float CACHE_FADE_SECONDS = 0.75f;
    static constexpr float FRAME_SECONDS_MIN = 1.0f / 240.0f;
    static constexpr float FRAME_SECONDS_MAX = 0.1f;
    std::chrono::steady_clock::time_point frame_clock;
    float frame_seconds = 1.0f / 60.0f;
    bool frame_clock_valid = false;
    uint32_t tiles_y = 0;
    bool reset = true;
    bool pixel_rays = false;
    uint32_t pixel_stride_x = 4;
    uint32_t pixel_stride_y = 4;
    uint32_t gi_filter_count = GI_FILTER_PASSES;
    uint32_t gi_filter_active = GI_FILTER_PASSES;
    float ray_budget_scale = 1.0f;
    bool pixel_active = false;
    bool pixel_gi_active = false;
    bool trace_active = false;
    bool ray_debug = false;

    void _create_passes();
    void _gi_histories_fit(RenderGraph& g);
    float _pixel_ray_density() const;
    void _collect(uint64_t p_epoch, bool p_all);
    bool _upload_entities(uint32_t p_slot);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
