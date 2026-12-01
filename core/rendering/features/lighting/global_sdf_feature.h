#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <vector>

namespace lumen {

using namespace glm;

struct GlobalSdfFeature : Feature
{
    static constexpr uint32_t LEVELS = 6;
    static constexpr uint32_t MAX_LEVELS = 8;
    static constexpr uint32_t RES = 96;
    static constexpr uint32_t CHUNK = 16;
    static constexpr uint32_t MAX_JOBS = 65535;
    static constexpr uint32_t MAX_ITEMS = 65534;
    static constexpr float BASE_VOXEL = 0.125f;
    static constexpr float JOINT_BOX_SCALE = 0.7f;
    static constexpr uint32_t CLEAR_GROUPS_X = 4096;
    static constexpr uint32_t NEAR_RES = 32;
    static constexpr float NEAR_CELL = 2.0f;
    static constexpr uint32_t NEAR_MAX_ENTRIES = 1u << 20;
    static constexpr float MESH_EXPAND_VOXELS = 0.5f;
    static constexpr float BAND = 4.0f;
    static constexpr float SMALL_VOXELS = 0.5f;
    static constexpr uint32_t JOB_MESH = 0;
    static constexpr uint32_t JOB_BOX = 1;

    struct InfoGpu {
        vec4 level[MAX_LEVELS];
        uint32_t level_count;
        uint32_t res;
        float band;
        uint32_t item_count;
        uint64_t items;
        uint64_t near_offsets;
        uint64_t near_items;
        vec4 near_origin;
        uint32_t near_res;
        float near_margin;
        uint32_t _pad[2];
    };
    static_assert(sizeof(InfoGpu) == 200, "InfoGpu must match GlobalSdfInfo");

    struct ItemGpu {
        vec4 world_to_local[3];
        uint64_t data;
        uvec3 dims;
        float voxel;
        vec3 origin;
        uint32_t slot_base;
        uint32_t tint;
        uint32_t kind;
        float scale;
        float expand;
        vec3 box_half;
        uint32_t _pad0;
        vec3 bounds_min;
        uint32_t _pad1;
        vec3 bounds_max;
        uint32_t _pad2;
    };
    static_assert(sizeof(ItemGpu) == 152, "ItemGpu must match SdfItem");

    struct JobGpu {
        vec4 world_to_local[3];
        uint64_t data;
        uvec3 dims;
        float voxel;
        vec3 origin;
        float scale;
        ivec3 base;
        uint32_t level;
        uvec3 count;
        uint32_t slot_base;
        vec3 box_half;
        uint32_t kind;
        uint32_t item;
        uint32_t _pad;
    };
    static_assert(sizeof(JobGpu) == 144, "JobGpu must match SdfJob");

    struct Item {
        JobGpu job;
        uint32_t tint;
        vec3 bounds_min;
        vec3 bounds_max;
    };

    RenderGraph::Pass clear_pass;
    RenderGraph::Pass stamp_pass;
    drivers::DeviceDriverVulkan::Pipeline clear_pipe;
    drivers::DeviceDriverVulkan::Pipeline stamp_pipe;
    drivers::DeviceDriverVulkan::Buffer sdf;
    std::vector<drivers::DeviceDriverVulkan::Buffer> info_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> job_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> item_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> near_offset_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> near_item_buffers;
    std::vector<uint32_t> near_counts;
    std::vector<uint32_t> near_offsets;
    std::vector<uint32_t> near_entries;
    std::vector<ItemGpu> gpu_items;
    std::vector<Item> items;
    std::vector<JobGpu> jobs;
    InfoGpu info{};
    uint32_t slot = 0;
    bool active = false;

    VkDeviceAddress info_address() const { return slot < info_buffers.size() ? info_buffers[slot].device_address : 0; }

    void _create_passes();
    void _gather_items();
    void _build_jobs();
    void _build_near();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
