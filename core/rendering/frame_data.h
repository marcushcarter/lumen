#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/scene_gpu.h>
#include <core/rendering/debug_draw.h>
#include <core/rendering/instance_bvh.h>
#include <core/assets/guid.h>
#include <core/scene/scene_settings.h>
#include <core/base/error.h>
#include <vector>
#include <glm/glm.hpp>

namespace hh {

struct StaticInstances
{
    std::vector<Instance> instances;
    std::vector<Transform> transforms;
    std::vector<uint32_t> meshlet_counts;
    std::vector<vec3> bounds_min;
    std::vector<vec3> bounds_max;
    InstanceBvh bvh;
    uint32_t meshlet_ref_capacity = 0;

    uint64_t version = 0;
    uint64_t world_version = UINT64_MAX;
    uint64_t geometry_version = UINT64_MAX;
    uint64_t model_version = UINT64_MAX;
    std::vector<uint64_t> uploaded_version;

    uint32_t count() { return (uint32_t)instances.size(); }

    void clear() {
        instances.clear();
        transforms.clear();
        meshlet_counts.clear();
        bounds_min.clear();
        bounds_max.clear();
        bvh.clear();
        meshlet_ref_capacity = 0;
        world_version = UINT64_MAX;
        geometry_version = UINT64_MAX;
        model_version = UINT64_MAX;
        version++;
    }
};

struct PoseComponent;

struct ShadowTuning
{
    uint32_t cascade_size[SUN_CASCADE_COUNT] = { 2048, 2048, 2048, 2048, 2048, 2048 };
    float dynamic_splits[SUN_DYNAMIC_COUNT] = { 16.0f, 64.0f };
    float static_radius[2] = { 160.0f, 640.0f };
    float terrain_radius = 2000.0f;
    float near_field_radius_max = 4.0f;
    float caster_lod_distance[SUN_CASCADE_COUNT] = { 2.0f, 8.0f, 25.0f, 50.0f, 150.0f, 0.0f };
    float min_caster_texels = 2.0f;
};

struct SunCascadeCache
{
    mat4 view_proj = mat4(1.0f);
    vec4 params = vec4(0.0f);
    vec4 planes[SUN_CASCADE_MAX_PLANES] = {};
    uint32_t plane_count = 0;
    vec4 sphere = vec4(0.0f);
    vec3 sun = vec3(0.0f);
    uint64_t frame = 0;
    uint32_t size = 0;
    bool valid = false;
};

static constexpr uint32_t DEV_CASCADE_SIZE = 512;
static constexpr float DEV_CASCADE_SPLIT = 30.0f;
static constexpr float DEV_CASTER_LOD_DISTANCE = 2000.0f;

struct FrameData
{
    static constexpr uint32_t JOINT_FRAMES = 4;

    std::vector<Instance> instances_scratch;
    std::vector<Transform> transforms_scratch;
    std::vector<SkinInstance> skins_scratch;
    std::vector<uint32_t> candidates;
    uint32_t instance_count = 0;
    uint32_t candidate_count = 0;
    uint32_t meshlet_ref_capacity = 0;

    static constexpr float DEFAULT_EXPOSURE = 0.5f;
    static constexpr float HDR_PAPER_NITS = 203.0f;

    DirectLight direct_light{ vec3(0.0f, -1.0f, 0.0f), 0.0f, vec3(0.0f), UINT32_MAX };
    EnvironmentSettings environment;
    float exposure = DEFAULT_EXPOSURE;
    float light_reference = 0.0f;
    float night = 0.0f;

    uint32_t player_instance = UINT32_MAX;
    float player_lod_density = 0.0f;
    vec3 player_box_min = vec3(0.0f);
    vec3 player_box_max = vec3(0.0f);

    float px_per_unit = 1.0f;
    float screen_px_per_unit = 1.0f;
    float aspect = 1.0f;

    vec4 sun_cascade_sphere[SUN_CASCADE_COUNT] = {};
    bool sun_cascade_history[SUN_CASCADE_COUNT] = {};
    bool sun_cascade_render[SUN_CASCADE_COUNT] = {};
    SunCascadeCache sun_cache[SUN_CASCADE_COUNT];
    uint64_t sun_frame = 0;
    bool sun_contact = false;
    bool plain_materials = false;
    bool reflections = true;
    bool dev = false;
    bool lit = true;
    bool ray_tracing = true;
    bool gi_dense = false;
    bool world_sdf = false;
    bool hiz_history_valid = false;

    uint32_t output_width = 0;
    uint32_t output_height = 0;
    drivers::Upscaler upscaler = drivers::Upscaler::OFF;
    vec2 jitter_px = vec2(0.0f);
    float mip_bias = 0.0f;
    float hdr_peak = 0.0f;
    float fov_y = 1.0f;
    bool upscale_reset = true;
    float contrast = 1.0f;
    float motion_blur = 0.0f;
    ShadowTuning shadow;

    CameraUniform camera{};

    std::vector<DebugLine> debug_lines;

    struct EntityCache {
        mat4 prev_mtx;
        uint64_t frame = 0;
        uint32_t generation = UINT32_MAX;
        uint32_t mesh_index = UINT32_MAX;
        uint32_t slot_base = 0;
        Guid model;
        uint64_t model_version = UINT64_MAX;
        std::vector<mat4> prev_skin;
        std::vector<mat4> prev_view_skin;
        vec3 prev_box_min = vec3(0.0f);
        vec3 prev_box_max = vec3(0.0f);
        uint64_t skin_revision = UINT64_MAX;
        uint32_t joint_base = UINT32_MAX;
        uint32_t joint_size = 0;
        uint64_t written_curr[JOINT_FRAMES] = { UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX };
        uint64_t written_prev[JOINT_FRAMES] = { UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX };
        uint32_t skin_vertex_base = UINT32_MAX;
        uint32_t skin_vertex_size = 0;
        uint32_t skin_slot = UINT32_MAX;
    };
    std::vector<EntityCache> entity_cache;

    struct SkinJob {
        uint32_t entity_index;
        uint32_t skin_id;
        const PoseComponent* pose;
        uint32_t mesh_index;
        bool continuous;
    };
    std::vector<SkinJob> skin_jobs;
    std::vector<uvec2> joint_free;
    uint32_t joint_top = 0;
    bool joint_reset = false;
    JointMatrices* joint_target = nullptr;
    uint32_t joint_frame = 0;

    std::vector<uvec2> skin_vertex_free;
    uint32_t skin_vertex_top = 0;
    std::vector<uint32_t> skin_slot_free;
    uint32_t skin_slot_top = 0;
    uint32_t skin_frame = 2;
    uint32_t skin_work_capacity = 0;
    bool skin_states_clear = true;
    drivers::DeviceDriverVulkan::Buffer* skin_verts = nullptr;

    StaticInstances static_insts;

    void reset();
    uint32_t joint_alloc(uint32_t p_count);
    void joint_release(EntityCache& r_cache);
    bool skin_vertex_alloc(EntityCache& r_cache, uint32_t p_count);
    void joint_clear();
};

}
