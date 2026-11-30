#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/render_graph.h>
#include <core/rendering/scene_gpu.h>
#include <core/rendering/resources/rt_geometry.h>
#include <core/assets/lmesh.h>
#include <core/assets/rt_bvh.h>
#include <core/base/error.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace lumen {

struct FrameData;
struct GeometryPool;

struct RayTracingScene
{
    static constexpr float RAY_RANGE = 256.0f;
    static constexpr float REGION_STEP = 32.0f;
    static constexpr float MIN_SIZE_RATIO = 0.01f;
    static constexpr float LOD_ERROR_RATIO = 0.003f;
    static constexpr uint32_t MAX_SKINNED = 256;
    static constexpr float SKINNED_RANGE = 60.0f;
    static constexpr uint32_t MAX_SKIN_VERTICES = 4u * 1024 * 1024;
    static constexpr uint32_t TLAS_LEAF = 2;
    static constexpr uint32_t TLAS_MAX_LEAF = 4;
    static constexpr uint64_t SKIN_BLAS_KEEP_FRAMES = 120;
    static constexpr VkDeviceSize SECTION_ALIGN = 256;

    struct Layout {
        uint32_t instance_cap = 0;
        uint32_t node_cap = 0;
        uint32_t order_cap = 0;
        uint32_t job_cap = 0;
        uint32_t hw_cap = 0;
        VkDeviceSize instances_at = 0;
        VkDeviceSize nodes_at = 0;
        VkDeviceSize order_at = 0;
        VkDeviceSize jobs_at = 0;
        VkDeviceSize hw_at = 0;
        VkDeviceSize bytes = 0;
    };

    struct Slot {
        drivers::DeviceDriverVulkan::Buffer staging;
        drivers::DeviceDriverVulkan::Buffer scene;
        drivers::DeviceDriverVulkan::Buffer skin_positions;
        drivers::DeviceDriverVulkan::Buffer skin_nodes;
        drivers::DeviceDriverVulkan::Buffer scratch;
        RtAccel tlas;
        uint32_t tlas_capacity = 0;
        Layout layout;
        uint64_t static_stamp = UINT64_MAX;
    };

    struct SkinBlas {
        RtAccel blas;
        uint32_t mesh = UINT32_MAX;
        uint32_t lod = UINT32_MAX;
        uint64_t frame = 0;
        bool built = false;
    };

    struct SkinBuild {
        uint32_t entity;
        uint32_t mesh;
        uint32_t lod;
        uint32_t vertex_offset;
        VkDeviceSize scratch_offset;
        bool update;
    };

    drivers::DeviceDriverVulkan* dd = nullptr;
    GeometryPool* geometry = nullptr;
    uint32_t frame_count = 1;
    std::vector<Slot> slots;
    drivers::DeviceDriverVulkan::Pipeline skin_pipe;
    drivers::DeviceDriverVulkan::Pipeline refit_pipe;

    uint64_t static_version = UINT64_MAX;
    uint64_t static_rt_version = UINT64_MAX;
    uint64_t static_stamp = 0;
    bool static_valid = false;
    vec3 static_center = vec3(0.0f);
    std::vector<RtInstanceGpu> static_instances;
    std::vector<vec3> static_lo, static_hi;
    std::vector<RtBvhNode> static_nodes;
    std::vector<uint32_t> static_order;
    std::vector<VkAccelerationStructureInstanceKHR> static_hw;
    uint32_t static_root = RT_ROOT_NONE;

    std::vector<RtInstanceGpu> instances;
    std::vector<uint32_t> dynamic_lods;
    std::vector<uint32_t> skinned;
    std::vector<vec3> dynamic_lo, dynamic_hi;
    std::vector<RtBvhNode> nodes;
    std::vector<uint32_t> order;
    std::vector<RtSkinJob> jobs;
    std::vector<VkAccelerationStructureInstanceKHR> hw_instances;
    std::vector<SkinBuild> skin_builds;
    std::vector<VkBufferCopy> copies;
    std::unordered_map<uint32_t, SkinBlas> skin_blas;
    RtBvhResult bvh;

    RtSceneGpu header{};
    uint32_t slot = 0;
    uint32_t skin_vertices = 0;
    uint32_t skin_node_count = 0;
    uint32_t hw_count = 0;
    VkDeviceSize tlas_scratch_at = 0;
    VkDeviceAddress joints = 0;
    uint64_t frame_number = 0;
    bool prepared = false;

    RenderGraph::Pass upload_pass;
    RenderGraph::Pass skin_pass;
    RenderGraph::Pass refit_pass;
    RenderGraph::Pass build_pass;

    Error initialize(drivers::DeviceDriverVulkan& r_dd, GeometryPool& r_geometry, uint32_t p_frame_count);
    void shutdown();
    void reset();

    void prepare(const FrameData& p_frame, uint32_t p_slot, uint64_t p_frame_number);
    bool ensure(const FrameData& p_frame, RenderGraph& g);
    void build(RenderGraph& g);
    bool hardware() const;
    uint32_t static_count() const { return (uint32_t)static_instances.size(); }

    static bool keep(const vec3& p_center, const vec3& p_lo, const vec3& p_hi, float p_range);
    static VkAccelerationStructureInstanceKHR hw_instance(const RtInstanceGpu& p_instance, uint32_t p_index, VkDeviceAddress p_blas);
    void _static_rebuild(const FrameData& p_frame, const vec3& p_center);
    bool _layout(Slot& r_slot);
    void _create_passes();
    void _record_hardware(VkCommandBuffer p_cmd);
    static float lod_budget(float p_distance, const mat4& p_model);
    void _set_lod(RtInstanceGpu& r_instance, const RtGeometry::Mesh& p_mesh, uint32_t p_lod) const;
    bool _fit(drivers::DeviceDriverVulkan::Buffer& r_buffer, VkDeviceSize p_bytes, VkBufferUsageFlags p_usage, bool p_host, const char* p_name);
    uint32_t _tlas(const std::vector<vec3>& p_lo, const std::vector<vec3>& p_hi, uint32_t p_instance_base, uint32_t p_node_base, uint32_t p_order_base, std::vector<RtBvhNode>& r_nodes, std::vector<uint32_t>& r_order);
};

}
