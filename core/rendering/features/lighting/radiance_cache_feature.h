#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>

namespace lumen {

struct RadianceCacheFeature : Feature
{
    static constexpr const char* CACHE_NAME = "RadianceCache";
    static constexpr uint32_t CAPACITY = 1u << 20;
    static constexpr VkDeviceSize BYTES = (VkDeviceSize)CAPACITY * (4 + 16 + 16);
    static constexpr uint32_t UPDATE_BLOCK = 8;
    static constexpr uint32_t RESOLVE_GROUP = 256;
    static constexpr float BOOST = 0.5f;
    static constexpr float BOOST_SUN_COS = 0.99939f;
    static constexpr float BOOST_LIGHT_RATIO = 1.25f;

    RenderGraph::Pass resolve_pass;
    RenderGraph::Pass update_pass;
    drivers::DeviceDriverVulkan::Pipeline resolve_pipe;
    drivers::DeviceDriverVulkan::Pipeline update_pipe;
    drivers::DeviceDriverVulkan::Buffer cache;
    glm::vec3 last_sun = glm::vec3(0.0f);
    float last_light = -1.0f;
    float boost = 0.0f;
    uint32_t frame = 0;
    bool clear = true;
    bool active = false;

    static void write(RenderGraph::Builder& b);
    static VkDeviceAddress address(RenderGraph::CommandList& cl);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
