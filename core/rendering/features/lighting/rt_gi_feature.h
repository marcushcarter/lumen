#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct RtGiFeature : Feature
{
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass clamp_pass;
    RenderGraph::Pass filter_pass;
    drivers::DeviceDriverVulkan::Pipeline trace_sw_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_hw_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline clamp_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;

    drivers::DeviceDriverVulkan::Image slow[2];
    drivers::DeviceDriverVulkan::Image fast[2];
    drivers::DeviceDriverVulkan::Image guide[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool written = false;
    bool valid = false;

    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
