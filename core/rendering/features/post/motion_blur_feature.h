#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct MotionBlurFeature : Feature
{
    static constexpr const char* TILES = "MotionBlurTiles";
    static constexpr const char* NEIGHBORS = "MotionBlurNeighbors";
    static constexpr const char* PACKED = "MotionBlurPacked";
    static constexpr uint32_t TILE_DIVISOR = 45;
    static constexpr uint32_t MIN_TILE = 8;

    RenderGraph::Pass tile_pass;
    RenderGraph::Pass neighbor_pass;
    drivers::DeviceDriverVulkan::Pipeline tile_pipe;
    drivers::DeviceDriverVulkan::Pipeline neighbor_pipe;
    drivers::DeviceDriverVulkan::Sampler point_sampler;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t tile = 0;
    uint32_t tiles_x = 0;
    uint32_t tiles_y = 0;
    uint32_t frame = 0;

    void _create_tile_pass();
    void _create_neighbor_pass();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
