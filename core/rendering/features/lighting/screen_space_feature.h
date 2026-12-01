#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct ScreenSpaceFeature : Feature
{
    RenderGraph::Pass guide_pass;
    RenderGraph::Pass gi_trace_pass;
    RenderGraph::Pass gi_temporal_pass;
    RenderGraph::Pass gi_filter_pass;
    RenderGraph::Pass gi_filter2_pass;
    RenderGraph::Pass gi_filter3_pass;
    RenderGraph::Pass rf_trace_pass;
    RenderGraph::Pass rf_temporal_pass;
    RenderGraph::Pass rf_filter_pass;
    RenderGraph::Pass capture_pass;
    drivers::DeviceDriverVulkan::Pipeline guide_pipe;
    drivers::DeviceDriverVulkan::Pipeline gi_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline rf_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Pipeline capture_pipe;

    drivers::DeviceDriverVulkan::Image guide[2];
    drivers::DeviceDriverVulkan::Image gi_history[2];
    drivers::DeviceDriverVulkan::Image rf_history[2];
    drivers::DeviceDriverVulkan::Image prev_color;
    drivers::DeviceDriverVulkan::Image bounce;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool gi_enabled = true;
    bool rf_enabled = true;
    bool gi_written = false;
    bool gi_valid = false;
    bool rf_written = false;
    bool rf_valid = false;
    bool guide_written = false;
    bool captured = false;
    bool color_ready = false;
    bool active = false;

    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);
    void _add_temporal(RenderGraph::Pass& r_pass, const char* p_name, const char* p_out, bool p_create, bool p_reflection);
    void _add_filter(RenderGraph::Pass& r_pass, const char* p_pass, const char* p_name, const char* p_in, const char* p_out, bool p_create, uint32_t p_step, bool p_reflection);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

struct ScreenSpaceCaptureFeature : Feature
{
    ScreenSpaceFeature* owner = nullptr;

    void build(RenderGraph& g) override;
};

}
