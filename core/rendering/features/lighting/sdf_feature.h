#pragma once
#include <core/rendering/features/feature.h>
#include <core/rendering/scene_gpu.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace lumen {

struct SdfFeature : Feature
{
    static constexpr const char* CLIPMAP_NAME = "SdfClipmap";
    static constexpr const char* INSTANCES_NAME = "SdfInstances";
    static constexpr const char* LIST_NAME = "SdfUpdateList";
    static constexpr const char* MATERIALS_NAME = "SurfaceMaterials";
    static constexpr uint32_t MATERIAL_GROUP = 64;
    static constexpr const char* DISTANCE_NAMES[SDF_CLIPMAP_LEVELS] = { "SdfDistance0", "SdfDistance1", "SdfDistance2", "SdfDistance3", "SdfDistance4", "SdfDistance5", "SdfDistance6", "SdfDistance7" };
    static constexpr const char* MATERIAL_NAMES[SDF_CLIPMAP_LEVELS] = { "SdfMaterial0", "SdfMaterial1", "SdfMaterial2", "SdfMaterial3", "SdfMaterial4", "SdfMaterial5", "SdfMaterial6", "SdfMaterial7" };
    static constexpr int32_t SNAP_VOXELS = 4;
    static constexpr uint32_t REBUILDS_PER_FRAME = 1;
    static constexpr float MIN_INSTANCE_VOXELS = 1.0f;
    static constexpr VkDeviceSize UPLOAD_CHUNK_BYTES = 65536;

    struct Level {
        glm::ivec3 origin = glm::ivec3(0);
        bool valid = false;
        bool dirty = true;
    };

    struct Box {
        uint32_t level;
        glm::ivec3 min;
        glm::uvec3 size;
        uint32_t list_first;
        uint32_t list_count;
    };

    drivers::DeviceDriverVulkan::Pipeline update_pipe;
    drivers::DeviceDriverVulkan::Pipeline material_pipe;
    drivers::DeviceDriverVulkan::Sampler sampler;
    drivers::DeviceDriverVulkan::Image distance[SDF_CLIPMAP_LEVELS];
    drivers::DeviceDriverVulkan::Image material[SDF_CLIPMAP_LEVELS];
    drivers::DeviceDriverVulkan::Buffer instances;
    uint32_t instance_capacity = 0;
    RenderGraph::Pass update_pass;
    RenderGraph::Pass material_pass;
    uint32_t material_count = 0;

    Level levels[SDF_CLIPMAP_LEVELS];
    SdfClipmapGpu gpu{};
    std::vector<SdfInstance> cpu_instances;
    std::vector<uint32_t> list;
    std::vector<Box> boxes;
    uint64_t static_version = UINT64_MAX;
    uint64_t geometry_version = UINT64_MAX;
    bool upload_instances = false;
    bool active = false;

    static void read(RenderGraph::Builder& b, VkPipelineStageFlags2 p_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    static VkDeviceAddress address(RenderGraph::CommandList& cl);

    bool _ensure_images();
    void _ensure_instances(uint32_t p_count);
    void _gather_instances();
    void _invalidate();
    void _add_box(uint32_t p_level, glm::ivec3 p_min, glm::uvec3 p_size);
    void _schedule();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
