#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/scene_gpu.h>

namespace lumen {

struct DiffuseGIFeature;

struct LightingFeature : Feature
{
    RenderGraph::Pass lighting_pass;
    RenderGraph::Pass dev_pass;
    drivers::DeviceDriverVulkan::Pipeline lighting_pipes[SHADING_TILE_TYPES];
    drivers::DeviceDriverVulkan::Pipeline dev_pipe;
    uint32_t frame = 0;
    DiffuseGIFeature* diffuse = nullptr;

    void _create_lighting_pass();
    void _create_dev_pass();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
