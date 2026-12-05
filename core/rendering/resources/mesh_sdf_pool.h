#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/assets/lmesh.h>
#include <core/base/error.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

struct MeshSdfPool
{
    struct Mesh {
        drivers::DeviceDriverVulkan::Buffer buffer;
        drivers::DeviceDriverVulkan::Image texture;
        uvec3 dims = uvec3(0);
        float voxel = 0.0f;
        vec3 origin = vec3(0.0f);
        vec3 bounds_min = vec3(0.0f);
        vec3 bounds_max = vec3(0.0f);
    };

    struct Retired {
        uint64_t frame;
        drivers::DeviceDriverVulkan::Buffer buffer;
        drivers::DeviceDriverVulkan::Image texture;
    };

    drivers::DeviceDriverVulkan* dd = nullptr;
    uint32_t frame_count = 1;
    uint64_t frame_number = 0;
    uint64_t version = 0;
    std::vector<Mesh> meshes;
    std::vector<Retired> retired;

    Error initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count);
    void shutdown();
    void begin_frame(uint64_t p_frame_number);
    void load(uint32_t p_id, const LMeshSdf& p_sdf);
    void unload(uint32_t p_id);
    void clear();
    void _collect(bool p_all);

    const Mesh* get(uint32_t p_id) const { return p_id < meshes.size() && meshes[p_id].buffer.buffer && meshes[p_id].texture.image ? &meshes[p_id] : nullptr; }
};

}
