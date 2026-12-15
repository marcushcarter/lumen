#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <chrono>
#include <vector>

namespace lumen {

struct MotionBlurFeature;

struct PostProcessFeature : Feature
{
    static constexpr uint32_t HISTOGRAM_BINS = 64;
    static constexpr float HISTOGRAM_MIN_LOG = -20.0f;
    static constexpr float HISTOGRAM_MAX_LOG = 12.0f;
    static constexpr float EXPOSURE_KEY = 0.18f;
    static constexpr float HISTOGRAM_LOW = 0.1f;
    static constexpr float HISTOGRAM_HIGH = 0.9f;
    static constexpr float REFERENCE_SPEED = 4.0f;
    static constexpr float NIGHT_EV_START = -7.0f;
    static constexpr float NIGHT_EV_END = -17.0f;
    static constexpr float EXPOSURE_MIN_EV = -28.0f;
    static constexpr float EXPOSURE_MAX_EV = 4.0f;

    RenderGraph::Pass composite_pass;
    const char* source = "SceneColor";
    const MotionBlurFeature* motion_blur = nullptr;
    bool blur = false;
    RenderGraph::Pass histogram_pass;
    drivers::DeviceDriverVulkan::Pipeline composite_pipe;
    drivers::DeviceDriverVulkan::Pipeline histogram_pipe;
    drivers::DeviceDriverVulkan::Sampler linear_sampler;
    std::vector<drivers::DeviceDriverVulkan::Buffer> histogram_readback;
    std::vector<uint8_t> histogram_written;
    std::vector<float> histogram_scale;
    float reference_log = 0.0f;
    bool reference_valid = false;
    std::chrono::steady_clock::time_point last_time{};
    float adapted_ev = 0.0f;
    bool adapted_valid = false;

    void _create_composite_pass();
    void _create_histogram_pass();
    bool _histogram_ev(const uint32_t* p_bins, float& r_ev) const;
    void _exposure_update();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
