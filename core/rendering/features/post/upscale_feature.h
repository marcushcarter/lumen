#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <chrono>
#include <utility>
#include <vector>

namespace lumen {

struct UpscaleFeature : Feature
{
    static constexpr const char* OUTPUT = "UpscaledColor";
    static constexpr const char* HISTORY = "TaaHistory";

    RenderGraph::Pass sdk_pass;
    RenderGraph::Pass taa_pass;
    drivers::DeviceDriverVulkan::Pipeline taa_pipe;
    drivers::DeviceDriverVulkan::Sampler linear_sampler;
    drivers::DeviceDriverVulkan::Image history[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    bool history_written = false;
    bool history_valid = false;
    float history_exposure = 1.0f;
    std::chrono::steady_clock::time_point last_time{};
    float frame_dt_ms = 16.6f;
    drivers::Upscaler failed = drivers::Upscaler::OFF;

    void _create_sdk_pass();
    void _create_taa_pass();
    void _history_fit(RenderGraph& g, uint32_t p_width, uint32_t p_height);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
