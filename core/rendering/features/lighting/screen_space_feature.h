#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct TraceSceneFeature;
struct GiCacheFeature;

struct ScreenSpaceFeature : Feature
{
    const TraceSceneFeature* trace = nullptr;
    const GiCacheFeature* cache = nullptr;
    RenderGraph::Pass guide_pass;
    RenderGraph::Pass rf_trace_pass;
    RenderGraph::Pass rf_guide_pass;
    RenderGraph::Pass rf_temporal_pass;
    RenderGraph::Pass rf_filter_pass;
    RenderGraph::Pass capture_pass;
    RenderGraph::Pass ao_trace_pass;
    RenderGraph::Pass ao_temporal_pass;
    drivers::DeviceDriverVulkan::Pipeline guide_pipe;
    drivers::DeviceDriverVulkan::Pipeline rf_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline rf_guide_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Pipeline capture_pipe;
    drivers::DeviceDriverVulkan::Pipeline ao_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline ao_temporal_pipe;

    drivers::DeviceDriverVulkan::Image guide[2];
    drivers::DeviceDriverVulkan::Image rf_guide[2];
    drivers::DeviceDriverVulkan::Image rf_history[2];
    drivers::DeviceDriverVulkan::Image ao_history[2];
    drivers::DeviceDriverVulkan::Image prev_color;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    uint32_t frame = 0;
    uint32_t rf_frame = 0;
    bool rf_enabled = true;
    bool gi_guide = true;
    bool ao_enabled = true;
    uint32_t ao_slices = 1;
    uint32_t ao_steps = 3;
    bool ao_written = false;
    bool ao_valid = false;
    bool guide_valid = false;
    bool rf_active = false;
    bool rf_written = false;
    bool rf_valid = false;
    bool guide_written = false;
    bool captured = false;
    bool color_ready = false;
    bool active = false;

    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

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
