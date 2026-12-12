#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <chrono>

namespace lumen {

struct GiCacheFeature : Feature
{
    static constexpr uint32_t CAPACITY = 262144;
    static constexpr uint32_t STRIDE = 10;
    static constexpr VkDeviceSize BUFFER_SIZE = (VkDeviceSize)CAPACITY * (STRIDE + 1) * sizeof(uint32_t);
    static constexpr float HISTORY_SECONDS = 0.2f;
    static constexpr float EVICT_SECONDS = 30.0f;
    static constexpr float FRAME_SECONDS_MIN = 1.0f / 240.0f;
    static constexpr float FRAME_SECONDS_MAX = 0.1f;

    RenderGraph::Pass clear_pass;
    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass debug_pass;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline debug_pipe;
    drivers::DeviceDriverVulkan::Buffer cache;
    std::chrono::steady_clock::time_point frame_clock;
    float frame_seconds = 1.0f / 60.0f;
    bool frame_clock_valid = false;
    uint32_t frame = 1;
    bool reset = true;
    bool running = false;

    void _create_passes();
    void build_resolve(RenderGraph& g);
    void build_debug(RenderGraph& g);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
