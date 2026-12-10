#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace lumen {

struct TraceSceneFeature : Feature
{
    static constexpr uint32_t MODE_BOUNDS = 0;
    static constexpr uint32_t MODE_MORTON = 1;
    static constexpr uint32_t MODE_HISTOGRAM = 2;
    static constexpr uint32_t MODE_SCAN = 3;
    static constexpr uint32_t MODE_SCATTER = 4;
    static constexpr uint32_t MODE_HIERARCHY = 5;
    static constexpr uint32_t MODE_FIT = 6;
    static constexpr uint32_t SKINNED_BUDGET_WORDS = 16u * 1024 * 1024;
    static constexpr uint32_t SKINNED_NONE = 0xFFFFFFFFu;
    static constexpr uint32_t MATERIAL_GROUP = 64;
    static constexpr float MIN_ANGULAR_SIZE = 0.01f;
    static constexpr float LOD_ANGULAR_SIZE = 0.06f;
    static constexpr VkDeviceSize UPDATE_CHUNK_BYTES = 65536;

    struct RefitCandidate {
        float distance;
        uint32_t dynamic_index;
        uint32_t words;
        uint32_t proxy;
    };

    drivers::DeviceDriverVulkan::Pipeline build_pipe;
    drivers::DeviceDriverVulkan::Pipeline refit_pipe;
    drivers::DeviceDriverVulkan::Pipeline material_pipe;
    RenderGraph::Pass material_pass;
    uint32_t material_count = 0;
    RenderGraph::Pass static_pass;
    RenderGraph::Pass dynamic_pass;

    drivers::DeviceDriverVulkan::Buffer static_nodes;
    drivers::DeviceDriverVulkan::Buffer static_instances;
    uint32_t static_capacity = 0;
    uint64_t static_built = UINT64_MAX;
    uint64_t _static_version = UINT64_MAX;
    uint32_t static_count = 0;
    uint32_t dynamic_count = 0;
    uint32_t skinned_words = 0;
    std::vector<glm::uvec3> refit_jobs;
    std::vector<glm::uvec2> proxy_map;
    std::vector<uint32_t> dynamic_remap;
    std::vector<RefitCandidate> _candidates;

    static VkDeviceSize _node_bytes(uint32_t p_count);
    static VkDeviceSize _instance_bytes(uint32_t p_count);
    static VkDeviceSize _scratch_bytes(uint32_t p_count);
    void _ensure_static(uint32_t p_count);
    void _setup(RenderGraph::Builder& b, const char* p_nodes, const char* p_instances, const char* p_scratch);
    void _record(RenderGraph::CommandList& cl, uint32_t p_first, uint32_t p_count, const char* p_nodes, const char* p_instances, const char* p_scratch, VkDeviceAddress p_proxy_map, VkDeviceAddress p_remap);
    void _gather_dynamic(uint32_t p_dynamics);
    void _refit(RenderGraph::CommandList& cl);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
