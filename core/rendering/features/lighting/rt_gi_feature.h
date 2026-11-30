#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct RtGiFeature : Feature
{
    static constexpr uint32_t CACHE_DIM_X = 48;
    static constexpr uint32_t CACHE_DIM_Y = 24;
    static constexpr uint32_t CACHE_DIM_Z = 48;
    static constexpr uint32_t CACHE_LEVELS = 2;
    static constexpr uint32_t CACHE_CELLS = CACHE_DIM_X * CACHE_DIM_Y * CACHE_DIM_Z * CACHE_LEVELS;
    static constexpr uint32_t FILTER_PASSES = 1;
    static constexpr int32_t FILTER_RADIUS = 3;
    static constexpr uint32_t RESERVOIR_SIZE = 48;

    RenderGraph::Pass trace_pass;
    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass spatial_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass filter_pass[FILTER_PASSES];
    drivers::DeviceDriverVulkan::Pipeline trace_sw_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_hw_pipe;
    drivers::DeviceDriverVulkan::Pipeline spatial_sw_pipe;
    drivers::DeviceDriverVulkan::Pipeline spatial_hw_pipe;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;

    drivers::DeviceDriverVulkan::Image accum[2];
    drivers::DeviceDriverVulkan::Image guide[2];
    drivers::DeviceDriverVulkan::Image fast[2];
    drivers::DeviceDriverVulkan::Buffer cache;
    drivers::DeviceDriverVulkan::Buffer reservoirs[2];
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Buffer>> retired_buffers;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool written = false;
    bool valid = false;

    void _create_passes();
    void _histories_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);
    bool _create_cache();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
