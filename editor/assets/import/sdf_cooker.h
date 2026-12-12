#pragma once
#include <glm/glm.hpp>
#include <core/assets/lmesh.h>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

struct ImportStep;

struct SdfCooker
{
    static constexpr float VOXEL = 0.25f;
    static constexpr float PAD_VOXELS = 2.0f;
    static constexpr float SEED_VOXELS = 1.5f;
    static constexpr uint32_t MAX_AXIS = 192;
    static constexpr uint64_t MAX_SAMPLES = 2ull * 1024 * 1024;
    static constexpr uint32_t SOURCE_MAX_TRIS = 256u * 1024;
    static constexpr float SOURCE_ERROR_VOXELS = 0.25f;
    static constexpr float VOXEL_GROWTH = 1.05f;
    static constexpr float UNITS_PER_VOXEL = 64.0f;
    static constexpr uint32_t SWEEP_ROUNDS = 2;
    static constexpr uint32_t MAX_THREADS = 16;
    static constexpr uint32_t PROGRESS_TRIS = 1024;
    static constexpr uint32_t PROGRESS_POLL_MS = 15;

    struct Stats {
        float voxel = 0.0f;
        uvec3 dims = uvec3(0);
        uint32_t source_tris = 0;
        uint32_t words = 0;
    };

    struct Field {
        uvec3 dims = uvec3(0);
        vec3 origin = vec3(0.0f);
        float voxel = 0.0f;
        std::vector<float> dist;
        std::vector<vec3> closest;
        std::vector<vec3> face_normal;
        std::vector<uint16_t> slots;
    };

    static std::vector<uint32_t> bake(const std::vector<vec3>& p_positions, const std::vector<uint32_t>& p_vertex_slots, const std::vector<uint32_t>& p_indices, const ImportStep* p_step, Stats& r_stats, Field* r_field = nullptr);
};

}
