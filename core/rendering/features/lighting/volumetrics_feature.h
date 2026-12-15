#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <chrono>
#include <utility>
#include <vector>

namespace lumen {

struct VolumetricsFeature : Feature
{
    static constexpr uint32_t FROXEL_X = 160;
    static constexpr uint32_t FROXEL_Y = 90;
    static constexpr uint32_t FROXEL_Z = 64;
    static constexpr float FROXEL_FAR = 256.0f;
    static constexpr uint32_t SHAPE_SIZE = 128;
    static constexpr uint32_t DETAIL_SIZE = 32;
    static constexpr uint32_t WEATHER_SIZE = 512;
    static constexpr uint32_t SHADOW_SIZE = 256;
    static constexpr float CLOUD_SHADOW_EXTENT = 24000.0f;
    static constexpr double WIND_WRAP = 60000.0;
    static constexpr uint32_t CLOUD_SCALE = 2;

    using Image = drivers::DeviceDriverVulkan::Image;

    Image shape;
    Image detail;
    Image weather;
    Image cloud_shadow;
    Image fog_volume;
    Image inject[2];
    Image cloud_color;
    Image cloud_depth;
    Image history_color[2];
    Image history_depth[2];
    drivers::DeviceDriverVulkan::Sampler wrap_sampler;
    drivers::DeviceDriverVulkan::Pipeline noise_pipe;
    drivers::DeviceDriverVulkan::Pipeline shadow_pipe;
    drivers::DeviceDriverVulkan::Pipeline inject_pipe;
    drivers::DeviceDriverVulkan::Pipeline integrate_pipe;
    drivers::DeviceDriverVulkan::Pipeline cloud_pipe;
    RenderGraph::Pass noise_pass;
    RenderGraph::Pass shadow_pass;
    RenderGraph::Pass inject_pass;
    RenderGraph::Pass integrate_pass;
    RenderGraph::Pass cloud_pass;
    std::vector<std::pair<uint64_t, Image>> retired;

    bool noise_ready = false;
    bool inject_written = false;
    bool inject_valid = false;
    bool cloud_written = false;
    bool cloud_valid = false;
    uint32_t parity = 0;
    uint32_t frame = 0;
    glm::vec3 prev_camera = glm::vec3(0.0f);
    glm::vec3 camera = glm::vec3(0.0f);
    glm::dvec2 wind_offset = glm::dvec2(0.0);
    std::chrono::steady_clock::time_point last_time{};
    bool time_valid = false;

    void _create_passes();
    void _clouds_fit(RenderGraph& g);
    void _collect(uint64_t p_epoch, bool p_all);
    void _publish(bool p_fog, bool p_clouds);
    Image _make(const char* p_name, VkFormat p_format, uint32_t p_w, uint32_t p_h, uint32_t p_d);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
