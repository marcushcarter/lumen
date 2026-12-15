#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <vector>
#include <utility>

namespace lumen {

struct WaterFeature;
struct TraceSceneFeature;

struct DebugViewFeature : Feature
{
    uint32_t view = 0;
    uint32_t pass_view = 0;
    bool overdraw_active = false;
    WaterFeature* water = nullptr;
    TraceSceneFeature* trace = nullptr;

    RenderGraph::Pass overdraw_raster_pass;
    RenderGraph::Pass overdraw_raster_pass_2;
    RenderGraph::Pass viewport_resolve_pass;
    drivers::DeviceDriverVulkan::Pipeline overdraw_compact_pipe;
    drivers::DeviceDriverVulkan::Pipeline overdraw_two_sided_pipe;
    drivers::DeviceDriverVulkan::Pipeline viewport_resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline viewport_copy_pipe;
    drivers::DeviceDriverVulkan::Pipeline proxy_trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline shadow_debug_pipe;
    drivers::DeviceDriverVulkan::Pipeline volumetrics_debug_pipe;
    uint32_t proxy_seed = 0;
    drivers::DeviceDriverVulkan::Image accum;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> accum_retired;
    uint32_t accum_count = 0;
    uint32_t accum_op = 0;
    float accum_key[28] = {};
    bool accum_active = false;

    void _accum_fit(RenderGraph& g);
    void _accum_collect(uint64_t p_epoch, bool p_all);

    void _create_viewport(RenderGraph::Builder& b, const char* p_size_from);
    void _overdraw_raster_setup(RenderGraph::Builder& b, uint32_t phase);
    void _overdraw_raster_execute(RenderGraph::CommandList& cl, uint32_t phase);
    void _create_overdraw_raster_passes();
    void _create_viewport_resolve_pass();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
