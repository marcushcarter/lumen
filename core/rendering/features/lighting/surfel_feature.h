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

struct SurfelFeature : Feature
{
    static constexpr uint32_t CAPACITY = 65536;
    static constexpr uint32_t CASCADES = 7;
    static constexpr uint32_t GRID = 16;
    static constexpr uint32_t CELLS = CASCADES * GRID * GRID * GRID;
    static constexpr uint32_t ITEM_CAPACITY = CAPACITY * 16;
    static constexpr uint32_t SCAN_BLOCK = 1024;
    static constexpr uint32_t SCAN_BLOCKS = CELLS / SCAN_BLOCK;
    static constexpr float BASE_CELL = 1.0f;
    static constexpr uint32_t VIS_BINS = 8;
    static constexpr uint32_t STALE_FRAMES = 600;
    static constexpr float RADIUS_PIXELS = 40.0f;
    static constexpr float RADIUS_MIN = 0.5f;
    static constexpr float RADIUS_MAX = 4.0f;
    static constexpr uint32_t SPAWN_TILE = 64;
    static constexpr uint32_t ENTRY_OFFSET = 512;
    static constexpr uint32_t ENTRY_EMPTY = 0xFFFFFFFFu;
    static constexpr uint32_t MODE_ID = 1;
    static constexpr uint32_t MODE_SAMPLES = 2;
    static constexpr uint32_t MODE_GI = 3;
    static constexpr uint32_t MODE_LIGHT = 4;

    struct HeaderGpu {
        uint64_t counters;
        uint64_t free_list;
        uint64_t surfels;
        uint64_t world;
        uint64_t light;
        uint64_t meta;
        uint64_t accum;
        uint64_t alive;
        uint64_t alive_prev;
        uint64_t cell_count;
        uint64_t cell_offset;
        uint64_t block_offset;
        uint64_t cell_items;
        uint64_t vis;
        uint64_t entries;
        vec4 cascade[CASCADES];
        uint32_t entry_mask;
        uint32_t frame;
        uint32_t capacity;
        uint32_t item_capacity;
        uint32_t static_instances;
        float radius_scale;
        float radius_min;
        float radius_max;
        uint32_t stale_frames;
    };
    static_assert(sizeof(HeaderGpu) <= ENTRY_OFFSET, "HeaderGpu must fit before the entries");
    static_assert(CELLS % SCAN_BLOCK == 0 && SCAN_BLOCKS < 256, "Surfel scan expects whole blocks and one block pass");

    struct Offsets {
        VkDeviceSize counters;
        VkDeviceSize free_list;
        VkDeviceSize surfels;
        VkDeviceSize world;
        VkDeviceSize light;
        VkDeviceSize meta;
        VkDeviceSize accum;
        VkDeviceSize alive[2];
        VkDeviceSize args;
        VkDeviceSize vis;
        VkDeviceSize cell_count;
        VkDeviceSize cell_offset;
        VkDeviceSize block_offset;
        VkDeviceSize cell_items;
        VkDeviceSize total;
    };

    RenderGraph::Pass init_pass;
    RenderGraph::Pass clear_pass;
    RenderGraph::Pass begin_pass;
    RenderGraph::Pass transform_pass;
    RenderGraph::Pass scan_pass;
    RenderGraph::Pass scan_blocks_pass;
    RenderGraph::Pass insert_pass;
    RenderGraph::Pass spawn_pass;
    RenderGraph::Pass visibility_pass;
    RenderGraph::Pass integrate_pass;
    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass debug_pass;
    RenderGraph::Pass pixel_trace_pass;
    RenderGraph::Pass pixel_temporal_pass;
    RenderGraph::Pass pixel_filter_pass[3];
    RenderGraph::Pass pixel_stabilize_pass;
    drivers::DeviceDriverVulkan::Pipeline init_pipe;
    drivers::DeviceDriverVulkan::Pipeline begin_pipe;
    drivers::DeviceDriverVulkan::Pipeline transform_pipe;
    drivers::DeviceDriverVulkan::Pipeline scan_pipe;
    drivers::DeviceDriverVulkan::Pipeline scan_blocks_pipe;
    drivers::DeviceDriverVulkan::Pipeline insert_pipe;
    drivers::DeviceDriverVulkan::Pipeline spawn_pipe;
    drivers::DeviceDriverVulkan::Pipeline visibility_pipe;
    drivers::DeviceDriverVulkan::Pipeline integrate_pipe;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline debug_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_filter_pipe;
    drivers::DeviceDriverVulkan::Pipeline pixel_stabilize_pipe;
    drivers::DeviceDriverVulkan::Image gi_history[2];
    drivers::DeviceDriverVulkan::Image gi_stable[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;
    drivers::DeviceDriverVulkan::Sampler point_sampler;
    drivers::DeviceDriverVulkan::Buffer data;
    std::vector<drivers::DeviceDriverVulkan::Buffer> headers;
    std::vector<uvec4> entries;
    Offsets offsets{};
    const GlobalSdfFeature* sdf = nullptr;
    const ScreenSpaceFeature* screen_space = nullptr;
    uint32_t gi_parity = 0;
    bool gi_written = false;
    bool gi_valid = false;
    bool active = false;
    uint32_t slot = 0;
    uint32_t frame = 0;
    uint32_t view = 0;
    uint32_t entry_capacity = 0;
    bool initialized = false;

    void _create_passes();
    void _build_entries();
    void _gi_histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);
    void build_pixel(RenderGraph& g);
    VkDeviceAddress _header_address() const { return slot < headers.size() ? headers[slot].device_address : 0; }

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

struct SurfelPixelFeature : Feature
{
    SurfelFeature* owner = nullptr;

    void build(RenderGraph& g) override { if (owner) owner->build_pixel(g); }
};

}
