#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct RtGiFeature : Feature
{
    RenderGraph::Pass surfel_clear_pass;
    RenderGraph::Pass surfel_init_pass;
    RenderGraph::Pass surfel_evict_pass;
    RenderGraph::Pass surfel_cell_evict_pass;
    RenderGraph::Pass surfel_update_pass;
    RenderGraph::Pass surfel_list_reset_pass;
    RenderGraph::Pass surfel_spawn_pass;
    RenderGraph::Pass surfel_entities_pass;
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass clamp_pass;
    RenderGraph::Pass filter_pass;
    RenderGraph::Pass capture_pass;
    drivers::DeviceDriverVulkan::Pipeline trace_sw_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_hw_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline clamp_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;
    drivers::DeviceDriverVulkan::Pipeline capture_pipe;
    drivers::DeviceDriverVulkan::Pipeline surfel_maintain_pipe;
    drivers::DeviceDriverVulkan::Pipeline surfel_spawn_pipe;
    drivers::DeviceDriverVulkan::Pipeline surfel_entities_pipe;
    drivers::DeviceDriverVulkan::Pipeline surfel_update_sw_pipe;
    drivers::DeviceDriverVulkan::Pipeline surfel_update_hw_pipe;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;
    drivers::DeviceDriverVulkan::Buffer surfel_cache;
    drivers::DeviceDriverVulkan::Buffer surfel_list;
    uint32_t surfel_budget = 0;
    uint32_t surfel_static_count = 0;
    uint32_t surfel_dynamic_count = 0;
    bool surfel_reset = true;
    bool surfel_init = true;
    bool surfel_header = true;

    drivers::DeviceDriverVulkan::Image slow[2];
    drivers::DeviceDriverVulkan::Image fast[2];
    drivers::DeviceDriverVulkan::Image guide[2];
    drivers::DeviceDriverVulkan::Image moments[2];
    drivers::DeviceDriverVulkan::Image prev_color;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool written = false;
    bool valid = false;
    bool captured = false;
    bool color_ready = false;
    bool active = false;

    void _create_passes();
    void _create_surfel_passes();
    void _histories_fit(RenderGraph& g);
    void _prev_color_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

struct RtGiCaptureFeature : Feature
{
    RtGiFeature* owner = nullptr;

    void build(RenderGraph& g) override;
};

}
