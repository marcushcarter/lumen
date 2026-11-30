#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/assets/lmesh.h>
#include <core/assets/rt_bvh.h>
#include <core/base/error.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

enum class RtBackend : uint32_t { SOFTWARE = 0, HARDWARE = 1 };

struct RtMeshGpu
{
    VkDeviceAddress positions;
    VkDeviceAddress attributes;
    VkDeviceAddress indices;
    VkDeviceAddress slots;
    VkDeviceAddress nodes;
    VkDeviceAddress skin;
    VkDeviceAddress levels;
    VkDeviceAddress lods;
    uint32_t vertex_count;
    uint32_t tri_count;
    uint32_t node_count;
    uint32_t lod_count;
    vec2 uv_min;
    vec2 uv_extent;
    vec3 center;
    uint32_t slot_width;
    vec3 half_extent;
    uint32_t _pad;
};

static_assert(sizeof(RtMeshGpu) == 128, "RtMeshGpu must match the GPU RtMesh layout");

struct RtAccel
{
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    drivers::DeviceDriverVulkan::Buffer buffer;
    VkDeviceAddress address = 0;
    VkDeviceSize build_scratch = 0;
    VkDeviceSize update_scratch = 0;
};

struct RtGeometry
{
    static constexpr uint32_t MAX_MESHES = 64u * 1024;
    static constexpr VkDeviceSize MAX_BUILD_SCRATCH = 128ull * 1024 * 1024;

    struct Mesh {
        drivers::DeviceDriverVulkan::Buffer buffer;
        RtMeshGpu gpu{};
        std::vector<LMeshRtLod> lods;
        std::vector<RtAccel> blas;
        bool skinned = false;

        uint32_t pick(float p_error_budget) const {
            for (uint32_t l = (uint32_t)lods.size(); l-- > 1;) if (lods[l].error <= p_error_budget) return l;
            return 0;
        }
        VkDeviceAddress nodes(uint32_t p_lod) const { return gpu.nodes + (VkDeviceAddress)lods[p_lod].node_first * sizeof(RtBvhNode); }
        VkDeviceAddress indices(uint32_t p_lod) const { return gpu.indices + lods[p_lod].index_offset; }
        VkIndexType index_type(uint32_t p_lod) const { return lods[p_lod].index16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32; }
        mat4 dequantize() const;
        VkDeviceAddress blas_address(uint32_t p_lod) const { return p_lod < blas.size() ? blas[p_lod].address : 0; }
    };

    struct PendingBuild {
        uint32_t mesh;
        uint32_t lod;
    };

    struct Retired {
        uint64_t frame;
        drivers::DeviceDriverVulkan::Buffer buffer;
        VkAccelerationStructureKHR accel;
    };

    drivers::DeviceDriverVulkan* dd = nullptr;
    RtBackend backend = RtBackend::SOFTWARE;
    uint32_t frame_count = 1;
    uint64_t frame_number = 0;
    uint64_t version = 0;

    drivers::DeviceDriverVulkan::Buffer table;
    drivers::DeviceDriverVulkan::Buffer scratch;
    std::vector<Mesh> meshes;
    std::vector<uint32_t> dirty;
    std::vector<PendingBuild> pending_builds;
    std::vector<Retired> retired;

    Error initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count);
    void shutdown();
    void begin_frame(uint64_t p_frame_number);
    void record(VkCommandBuffer p_cmd);

    void load(uint32_t p_id, const LMeshRtData& p_rt, bool p_skinned, const vec2& p_uv_min, const vec2& p_uv_extent);
    void unload(uint32_t p_id);
    void clear();

    bool hardware() const { return backend == RtBackend::HARDWARE; }
    const Mesh* get(uint32_t p_id) const { return p_id < meshes.size() && !meshes[p_id].lods.empty() ? &meshes[p_id] : nullptr; }
    VkDeviceAddress table_address() const { return table.device_address; }

    VkBufferUsageFlags input_usage() const;
    static VkAccelerationStructureGeometryKHR triangles(VkDeviceAddress p_positions, bool p_quantized, uint32_t p_vertex_count, VkDeviceAddress p_indices, VkIndexType p_index_type);
    RtAccel accel_create(VkAccelerationStructureTypeKHR p_type, const VkAccelerationStructureBuildGeometryInfoKHR& p_info, const uint32_t* p_max_primitives, const char* p_name);
    void accel_retire(RtAccel& r_accel);
    void buffer_retire(drivers::DeviceDriverVulkan::Buffer& r_buffer);
    void _collect(bool p_all);
    void _mark(uint32_t p_id);
};

}
