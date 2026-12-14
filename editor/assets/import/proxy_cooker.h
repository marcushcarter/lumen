#pragma once
#include <glm/glm.hpp>
#include <core/assets/lmesh.h>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

struct ImportStep;

struct ProxyCooker
{
    static constexpr uint32_t MIN_TRIS = 12;
    static constexpr uint32_t MIN_BUDGET_TRIS = 512;
    static constexpr uint32_t MAX_TRIS = 32000;
    static constexpr float BUDGET_TRIS_PER_SQUARE_METER = 24.0f;
    static constexpr float CREASE_DEGREES = 45.0f;
    static constexpr uint32_t HARD_CAP_SCALE = 3;
    static constexpr float CAP_ERROR_SCALE = 2.0f;
    static constexpr uint32_t SAH_MAX_DEPTH = 16;
    static constexpr float ERROR_RELATIVE = 0.003f;
    static constexpr float NORMAL_WEIGHT = 0.5f;
    static constexpr uint32_t LEAF_TRIS = 4;
    static constexpr uint32_t SAH_BINS = 12;
    static constexpr float INTERIOR_MAX_RADIUS = 2.0f;
    static constexpr uint32_t INTERIOR_DIRECTIONS = 128;
    static constexpr float INTERIOR_OFFSET = 1e-4f;
    static constexpr uint32_t LOD_MIN_TRIS = 256;
    static constexpr uint32_t LOD_RATIO = 8;
    static constexpr float LOD_ERROR_RELATIVE = 0.02f;
    static constexpr float PRUNE_ERROR_START = 0.005f;
    static constexpr float PRUNE_ERROR_MAX = 0.08f;
    static constexpr float PRUNE_ERROR_GROWTH = 2.0f;
    static constexpr float ROUGH_MIN_RADIUS = 0.3f;
    static constexpr float ROUGH_CLOSE_RADIUS = 0.25f;
    static constexpr float ROUGH_ERROR = 0.25f;
    static constexpr float ROUGH_LOD_ERROR = 0.75f;
    static constexpr float ROUGH_TRIS_PER_SQUARE_METER = 1.0f;
    static constexpr float REMESH_ISO_CELLS = 0.5f;
    static constexpr float REMESH_QEF_BIAS = 0.05f;
    static constexpr float SHARE_SDF = 0.7f;
    static constexpr float SHARE_SIMPLIFY = 0.1f;
    static constexpr float SHARE_BUILD = 0.2f;
    static constexpr float SHARE_LOD = 0.25f;

    struct Source {
        std::vector<vec3> positions;
        std::vector<i16vec2> normals;
        std::vector<uint32_t> vertex_slots;
        std::vector<SkinVertex> skin;
        std::vector<uint32_t> indices;
        float radius = 0.0f;
    };

    struct Stats {
        uint32_t source_tris = 0;
        uint32_t tris = 0;
        uint32_t vertices = 0;
        uint32_t nodes = 0;
        uint32_t depth = 0;
        uint32_t interior = 0;
        uint32_t lod_tris = 0;
        float error = 0.0f;
        float sdf_voxel = 0.0f;
        uvec3 sdf_dims = uvec3(0);
        uint32_t remesh_tris = 0;
        uint32_t sdf_words = 0;
    };

    static uint32_t budget(float p_area);
    static std::vector<uint32_t> cook(const Source& p_src, const ImportStep* p_step, Stats& r_stats);
};

}
