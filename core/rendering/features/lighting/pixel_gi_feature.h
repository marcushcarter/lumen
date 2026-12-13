#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct TraceSceneFeature;
struct GiCacheFeature;

struct PixelGIFeature : Feature
{
    static constexpr uint32_t FILTER_PASSES = 4;
    static constexpr float FRAMES_MAX = 12.0f;
    static constexpr uint32_t TILE_HALF = 16;
    static constexpr uint32_t TILE_STRIDE = 2 + 8 * 38;
    static constexpr float TILE_DECAY = 0.9f;

    RenderGraph::Pass pixel_pass;
    RenderGraph::Pass tile_pass;
    RenderGraph::Pass gather_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass filter_passes[FILTER_PASSES];
    drivers::DeviceDriverVulkan::Pipeline pixel_pipe;
    drivers::DeviceDriverVulkan::Pipeline tile_pipe;
    drivers::DeviceDriverVulkan::Pipeline gather_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Image history[2];
    drivers::DeviceDriverVulkan::Image position[2];
    const TraceSceneFeature* trace = nullptr;
    const GiCacheFeature* cache = nullptr;
    drivers::DeviceDriverVulkan::Buffer tiles;
    uint32_t tiles_x = 0;
    uint32_t tiles_y = 0;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Buffer>> retired_buffers;
    bool tiles_ready = false;
    uint32_t parity = 0;
    uint32_t frame = 0;
    static constexpr bool SCREEN_TRACE = true;

    uint32_t filter_count = 1;
    uint32_t filter_active = 1;
    bool written = false;
    bool valid = false;

    bool running = false;

    void reset() { written = valid = false; }
    VkDeviceSize tile_half_bytes() const { return (VkDeviceSize)tiles_x * tiles_y * TILE_STRIDE * sizeof(float); }
    VkDeviceAddress tile_address(uint32_t p_parity) const { return tiles.buffer ? tiles.device_address + p_parity * tile_half_bytes() : 0; }
    VkDeviceAddress current_tiles() const { return tiles_ready ? tile_address(parity) : 0; }
    void build_denoise(RenderGraph& g);
    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

struct GiLateFeature : Feature
{
    PixelGIFeature* gi = nullptr;
    GiCacheFeature* cache = nullptr;

    void build(RenderGraph& g) override;
};

}

