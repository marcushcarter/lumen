#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <glm/glm.hpp>
#include <unordered_map>
#include <vector>

namespace lumen {

using namespace glm;

struct GlobalSdfFeature : Feature
{
    static constexpr uint32_t LEVELS = 7;
    static constexpr uint32_t MAX_LEVELS = 8;
    static constexpr uint32_t RES = 64;
    static constexpr uint32_t CHUNK = 16;
    static constexpr uint32_t MAX_JOBS = 65535;
    static constexpr uint32_t MAX_ITEMS = 65534;
    static constexpr float BASE_VOXEL = 0.125f;
    static constexpr float JOINT_BOX_SCALE = 0.8f;
    static constexpr float JOINT_BOX_MIN = 0.03f;
    static constexpr float BAND = 4.0f;
    static constexpr float SMALL_VOXELS = 0.5f;
    static constexpr float DIRTY_MARGIN_VOXELS = 1.0f;
    static constexpr uint32_t NEAR_RES = 32;
    static constexpr float NEAR_CELL = 2.0f;
    static constexpr uint32_t NEAR_MAX_ENTRIES = 1u << 20;
    static constexpr float MESH_EXPAND_VOXELS = 0.5f;
    static constexpr uint32_t JOB_MESH = 0;
    static constexpr uint32_t JOB_CAPSULE = 1;
    static constexpr float SKIN_FULL_RATE_DISTANCE = 10.0f;
    static constexpr float SKIN_MID_RATE_DISTANCE = 40.0f;
    static constexpr uint32_t SKIN_MID_RATE = 4;
    static constexpr uint32_t SKIN_FAR_RATE = 16;
    static constexpr float SKIN_SINGLE_DISTANCE = 30.0f;
    static constexpr float SKIN_QUANTUM = 0.125f;

    struct InfoGpu {
        vec4 level[MAX_LEVELS];
        uvec4 wrap[MAX_LEVELS];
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
        uint64_t item_bounds;
        uint32_t level_texture[MAX_LEVELS];
        uint32_t sampler_index;
    };
    static_assert(sizeof(InfoGpu) == 368, "InfoGpu must match GlobalSdfInfo");
    static constexpr const char* LEVEL_NAMES[MAX_LEVELS] = { "GlobalSdfLevel0", "GlobalSdfLevel1", "GlobalSdfLevel2", "GlobalSdfLevel3", "GlobalSdfLevel4", "GlobalSdfLevel5", "GlobalSdfLevel6", "GlobalSdfLevel7" };

    static void read_levels(RenderGraph::Builder& b)
    {
        for (uint32_t l = 0; l < LEVELS; l++) {
            if (b.graph->image_resource(LEVEL_NAMES[l])) b.read_image(LEVEL_NAMES[l], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
    }

    struct ItemBoundsGpu {
        vec4 min_expand;
        vec4 max;
    };
    static_assert(sizeof(ItemBoundsGpu) == 32, "ItemBoundsGpu must match SdfItemBounds");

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
        uint32_t texture;
        vec3 bounds_min;
        uint32_t slots;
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
        uint32_t texture;
    };
    static_assert(sizeof(JobGpu) == 144, "JobGpu must match SdfJob");

    struct ClearJobGpu {
        ivec3 base;
        uint32_t level;
        uvec3 count;
        uint32_t _pad;
    };
    static_assert(sizeof(ClearJobGpu) == 32, "ClearJobGpu must match ClearJob");

    struct Item {
        JobGpu job;
        uint32_t tint;
        vec3 bounds_min;
        vec3 bounds_max;
        uint32_t owner = UINT32_MAX;
        uint32_t slots = 1;
    };

    struct Group {
        uint64_t key;
        uint64_t signature;
        vec3 bounds_min;
        vec3 bounds_max;
        uint32_t count;
        bool skinned;
    };

    struct Tracked {
        uint64_t signature;
        vec3 bounds_min;
        vec3 bounds_max;
        bool skinned;
    };

    struct Moved {
        vec3 bounds_min;
        vec3 bounds_max;
    };

    struct SkinCache {
        std::vector<Item> items;
        uint64_t last_frame;
        bool single;
    };

    struct Box {
        uint32_t level;
        ivec3 lo;
        ivec3 hi;
    };

    RenderGraph::Pass clear_pass;
    RenderGraph::Pass stamp_pass;
    RenderGraph::Pass pack_pass;
    drivers::DeviceDriverVulkan::Pipeline clear_pipe;
    drivers::DeviceDriverVulkan::Pipeline stamp_pipe;
    drivers::DeviceDriverVulkan::Pipeline pack_pipe;
    drivers::DeviceDriverVulkan::Image level_textures[LEVELS];
    drivers::DeviceDriverVulkan::Sampler linear_sampler;
    drivers::DeviceDriverVulkan::Buffer sdf;
    std::vector<drivers::DeviceDriverVulkan::Buffer> info_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> job_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> clear_job_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> item_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> bounds_buffers;
    std::vector<ItemBoundsGpu> gpu_bounds;
    std::vector<drivers::DeviceDriverVulkan::Buffer> near_offset_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> near_item_buffers;
    std::vector<Item> items;
    std::vector<ItemGpu> gpu_items;
    std::vector<Group> groups;
    std::vector<Box> updates;
    std::vector<JobGpu> jobs;
    std::vector<ClearJobGpu> clear_jobs;
    std::vector<uint32_t> near_counts;
    std::vector<uint32_t> near_offsets;
    std::vector<uint32_t> near_entries;
    std::unordered_map<uint64_t, Tracked> tracked;
    std::vector<Moved> moved;
    std::unordered_map<uint64_t, SkinCache> skin_cache;
    uint64_t frame_counter = 0;
    ivec3 level_origin[LEVELS] = {};
    InfoGpu info{};
    uint32_t slot = 0;
    uint64_t last_static_version = UINT64_MAX;
    uint64_t last_sdf_version = UINT64_MAX;
    uint64_t last_group_order = 0;
    bool last_terrain = false;
    bool valid = false;
    bool active = false;

    VkDeviceAddress info_address() const { return slot < info_buffers.size() ? info_buffers[slot].device_address : 0; }

    void _create_passes();
    void _gather_items();
    void _assign_items();
    void _update_levels(bool p_full);
    void _dirty_world(const vec3& p_min, const vec3& p_max);
    void _track_groups(bool p_all_dirty, bool p_record);
    void _build_jobs();
    void _build_near();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
