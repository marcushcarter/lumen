#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <utility>
#include <vector>

namespace lumen {

struct RtReferenceFeature : Feature
{
    static constexpr uint32_t FLAG_RESET = 1u << 0;
    static constexpr float MOVE_EPSILON = 1e-4f;

    RenderGraph::Pass trace_pass;
    drivers::DeviceDriverVulkan::Pipeline software_pipe;
    drivers::DeviceDriverVulkan::Pipeline hardware_pipe;
    drivers::DeviceDriverVulkan::Image history;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> retired;

    uint32_t frame = 0;
    uint32_t flags = 0;
    bool history_valid = false;
    glm::vec4 last_position = glm::vec4(0.0f);
    glm::vec4 last_planes[2] = {};
    glm::vec3 last_sun = glm::vec3(0.0f);
    uint32_t last_instances = 0;
    uint64_t last_scene = 0;

    uint64_t _scene_signature(const FrameData& p_frame) const;

    void _create_trace_pass();
    void _history_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
