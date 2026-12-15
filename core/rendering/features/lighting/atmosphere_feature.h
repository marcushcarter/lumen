#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct AtmosphereFeature : Feature
{
    enum Lut : uint32_t {
        LUT_TRANSMITTANCE,
        LUT_MULTI_SCATTER,
        LUT_SKY_VIEW,
        LUT_AERIAL,
        LUT_AMBIENT,
        LUT_SKY_SPECULAR,
        LUT_COUNT,
    };

    static constexpr VkExtent2D LUT_EXTENTS[LUT_COUNT] = { { 256, 64 }, { 32, 32 }, { 256, 128 }, { 32, 32 }, { 3, 1 }, { 128, 128 } };
    static constexpr uint32_t SPECULAR_MIPS = 6;
    static constexpr uint32_t AERIAL_DEPTH = 32;

    drivers::DeviceDriverVulkan::Image luts[LUT_COUNT];
    drivers::DeviceDriverVulkan::Sampler sampler;
    drivers::DeviceDriverVulkan::Pipeline pipe;
    RenderGraph::Pass pass;
    bool initialized = false;

    void _create_pass();
    void _barrier(RenderGraph::CommandList& cl, VkPipelineStageFlags2 p_src_stage, VkAccessFlags2 p_src_access, VkPipelineStageFlags2 p_dst_stage, VkAccessFlags2 p_dst_access);
    void _publish(bool p_active);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
