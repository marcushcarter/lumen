#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct GlobalSdfFeature;

struct SdfViewFeature : Feature
{
    RenderGraph::Pass trace_pass;
    drivers::DeviceDriverVulkan::Pipeline pipe;
    const GlobalSdfFeature* sdf = nullptr;

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
