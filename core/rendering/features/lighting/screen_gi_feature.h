#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct ScreenGiFeature : Feature
{
    static constexpr uint32_t MIPS = 5;
    static constexpr float RADIUS = 6.0f;
    static constexpr float THICKNESS = 0.5f;

    RenderGraph::Pass depth_pass;
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass denoise_pass;
    drivers::DeviceDriverVulkan::Pipeline depth_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline denoise_pipe;
    drivers::DeviceDriverVulkan::Sampler linear_sampler;

    drivers::DeviceDriverVulkan::Image color_history;
    drivers::DeviceDriverVulkan::Image accum[3][2];
    drivers::DeviceDriverVulkan::Image meta[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    bool color_captured = false;
    bool color_valid = false;
    bool accum_written = false;
    bool accum_valid = false;

    static uint32_t _mip_count(uint32_t p_width, uint32_t p_height);
    void _create_depth_pass();
    void _create_trace_pass();
    void _create_denoise_pass();
    drivers::DeviceDriverVulkan::Image _create_history(const char* p_name, VkFormat p_format, uint32_t p_width, uint32_t p_height, uint32_t p_mips);
    void _retire(RenderGraph& g, drivers::DeviceDriverVulkan::Image& r_image);
    void _retire_all(RenderGraph& g);
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

struct ScreenGiHistoryFeature : Feature
{
    ScreenGiFeature* gi = nullptr;

    RenderGraph::Pass capture_pass;
    drivers::DeviceDriverVulkan::Pipeline capture_pipe;

    void _create_capture_pass();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
