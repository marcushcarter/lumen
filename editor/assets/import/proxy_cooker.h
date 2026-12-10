#pragma once
#include <glm/glm.hpp>
#include <core/assets/lmesh.h>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

struct ProxyCooker
{
    static constexpr uint32_t MIN_TRIS = 12;
    static constexpr uint32_t MIN_BUDGET_TRIS = 256;
    static constexpr uint32_t MAX_TRIS = 4000;
    static constexpr float BUDGET_TRIS_PER_METER = 1500.0f;
    static constexpr uint32_t HARD_CAP_SCALE = 4;
    static constexpr float CAP_ERROR_SCALE = 2.0f;
    static constexpr uint32_t SAH_MAX_DEPTH = 16;
    static constexpr float ERROR_RELATIVE = 0.025f;
    static constexpr float NORMAL_WEIGHT = 0.5f;
    static constexpr uint32_t LEAF_TRIS = 4;
    static constexpr uint32_t SAH_BINS = 12;
    static constexpr float INTERIOR_MAX_RADIUS = 2.0f;
    static constexpr uint32_t INTERIOR_DIRECTIONS = 128;
    static constexpr float INTERIOR_OFFSET = 1e-4f;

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
        float error = 0.0f;
    };

    static uint32_t budget(float p_radius);
    static std::vector<uint32_t> cook(const Source& p_src, Stats& r_stats);
};

}
