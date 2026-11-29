#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/assets/lmesh.h>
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
    VkDeviceAddress blas;
    uint32_t vertex_count;
    uint32_t tri_count;
    uint32_t node_count;
    uint32_t level_count;
    vec2 uv_min;
    vec2 uv_extent;
};

static_assert(sizeof(RtMeshGpu) == 96, "RtMeshGpu must match the GPU RtMesh layout");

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
        std::vector<uint32_t> levels;
        RtAccel blas;
        bool skinned = false;
        bool built = false;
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
    std::vector<uint32_t> pending_builds;
    std::vector<Retired> retired;

    Error initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count);
    void shutdown();
    void begin_frame(uint64_t p_frame_number);
    void record(VkCommandBuffer p_cmd);

    void load(uint32_t p_id, const LMeshRtData& p_rt, bool p_skinned, const vec2& p_uv_min, const vec2& p_uv_extent);
    void unload(uint32_t p_id);
    void clear();

    bool hardware() const { return backend == RtBackend::HARDWARE; }
    const Mesh* get(uint32_t p_id) const { return p_id < meshes.size() && meshes[p_id].gpu.tri_count ? &meshes[p_id] : nullptr; }
    VkDeviceAddress table_address() const { return table.device_address; }

    VkBufferUsageFlags input_usage() const;
    RtAccel accel_create(VkAccelerationStructureTypeKHR p_type, const VkAccelerationStructureBuildGeometryInfoKHR& p_info, const uint32_t* p_max_primitives, const char* p_name);
    void accel_retire(RtAccel& r_accel);
    void buffer_retire(drivers::DeviceDriverVulkan::Buffer& r_buffer);
    void _collect(bool p_all);
    void _mark(uint32_t p_id);
};

}
