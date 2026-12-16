#pragma once
#include <core/rendering/features/feature.h>
#include <core/rendering/scene_gpu.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace lumen {

struct SdfFeature : Feature
{
    static constexpr const char* CLIPMAP_NAME = "SdfClipmap";
    static constexpr const char* INSTANCES_NAME = "SdfInstances";
    static constexpr const char* LIST_NAME = "SdfUpdateList";
    static constexpr const char* BOXES_NAME = "SdfUpdateBoxes";
    static constexpr uint32_t DISPATCH_WIDTH = 1024;
    static constexpr const char* MATERIALS_NAME = "SurfaceMaterials";
    static constexpr uint32_t MATERIAL_GROUP = 64;
    static constexpr const char* DISTANCE_NAMES[SDF_CLIPMAP_LEVELS] = { "SdfDistance0", "SdfDistance1", "SdfDistance2", "SdfDistance3", "SdfDistance4" };
    static constexpr const char* MATERIAL_NAMES[SDF_CLIPMAP_LEVELS] = { "SdfMaterial0", "SdfMaterial1", "SdfMaterial2", "SdfMaterial3", "SdfMaterial4" };
    static constexpr int32_t SNAP_VOXELS = 4;
    static constexpr uint32_t REBUILDS_PER_FRAME = 1;
    static constexpr float MIN_INSTANCE_VOXELS = 1.0f;
    static constexpr uint32_t DYNAMIC_LEVELS = 2;
    static constexpr uint32_t STATIC_REGION_LIMIT = 512;
    static constexpr size_t REGION_LIMIT = 4096;
    static constexpr uint64_t REGION_VOXEL_BUDGET = 128ull * 1024;
    static constexpr float DYNAMIC_MOVE_VOXELS = 0.25f;
    static constexpr float DYNAMIC_TURN_COS = 0.99863f;
    static constexpr float DYNAMIC_SCALE_TOLERANCE = 0.02f;
    static constexpr float REGION_PAD_VOXELS = 1.0f;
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

    struct Region {
        uint32_t level;
        glm::ivec3 min;
        glm::ivec3 max;
    };

    struct UpdateBox {
        glm::ivec3 min;
        uint32_t list_first;
        glm::uvec3 size;
        uint32_t list_count;
        float voxel;
        float band;
        float thicken;
        uint32_t group_first;
        uint32_t distance_slot;
        uint32_t material_slot;
        uint32_t groups_x;
        uint32_t groups_y;
    };
    static_assert(sizeof(UpdateBox) == 64, "UpdateBox must match the GPU SdfBox");

    struct Baked {
        mat4 model;
        vec3 lo;
        vec3 hi;
    };

    struct DynamicTracked {
        Baked baked[DYNAMIC_LEVELS];
        uint64_t content;
        uint32_t levels;
        uint64_t seen;
    };

    struct Tracked {
        vec3 lo;
        vec3 hi;
        uint64_t hash;
        uint32_t levels;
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
    std::vector<uint32_t> instance_levels;
    std::vector<uint32_t> static_to_cpu;
    uint32_t static_count = 0;
    std::unordered_map<uint32_t, Tracked> static_tracked;
    std::unordered_map<uint32_t, DynamicTracked> dynamic_tracked;
    uint64_t dynamic_frame = 0;
    std::vector<UpdateBox> gpu_boxes;
    uint32_t group_count = 0;
    std::unordered_map<uint32_t, Tracked> _scratch_tracked;
    uint64_t dynamic_hash = 0;
    std::vector<Region> regions;
    std::vector<uint32_t> list;
    std::vector<Box> boxes;
    std::vector<uint32_t> _candidates;
    uint64_t static_version = UINT64_MAX;
    uint64_t geometry_version = UINT64_MAX;
    uint64_t terrain_signature = UINT64_MAX;
    bool upload_static = false;
    bool upload_dynamic = false;
    bool active = false;

    static void read(RenderGraph::Builder& b, VkPipelineStageFlags2 p_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    static VkDeviceAddress address(RenderGraph::CommandList& cl);

    bool _ensure_images();
    void _ensure_instances(uint32_t p_count);
    uint32_t _instance_levels(const SdfInstance& p_s, bool p_dynamic) const;
    bool _make_instance(const Instance& p_inst, const mat4& p_model, SdfInstance& r_s) const;
    void _gather_static();
    void _gather_dynamic();
    void _diff(std::unordered_map<uint32_t, Tracked>& r_old, std::unordered_map<uint32_t, Tracked>& r_new, uint32_t& r_changes);
    void _dirty_world(uint32_t p_levels, vec3 p_lo, vec3 p_hi);
    void _dirty_move(uint32_t p_levels, vec3 p_old_lo, vec3 p_old_hi, vec3 p_lo, vec3 p_hi);
    static bool _moved(const mat4& p_baked, const mat4& p_model, float p_voxel);
    void _invalidate();
    void _add_box(uint32_t p_level, glm::ivec3 p_min, glm::uvec3 p_size);
    void _schedule();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
