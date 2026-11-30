#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace lumen {

using namespace glm;

static constexpr uint32_t RT_BVH_WIDTH = 4;
static constexpr uint32_t RT_BVH_NONE = 0xFFFFFFFFu;
static constexpr uint32_t RT_BVH_MAX_LEVELS = 64;

struct RtBvhNode
{
    vec3 origin;
    uint32_t exponents;
    uint32_t lo[3];
    uint32_t hi[3];
    uint32_t child[RT_BVH_WIDTH];
    uint32_t counts;
    uint32_t _pad;
};

static_assert(sizeof(RtBvhNode) == 64, "RtBvhNode must match the GPU RtNode layout");

struct RtBvhResult
{
    std::vector<uint32_t> order;
    std::vector<RtBvhNode> nodes;
    std::vector<uint32_t> levels;
    uint32_t root = RT_BVH_NONE;
};

void rt_bvh_pack(RtBvhNode& r_node, const vec3* p_lo, const vec3* p_hi, const uint32_t* p_child, const uint32_t* p_count, uint32_t p_n);
void rt_bvh_child_box(const RtBvhNode& p_node, uint32_t p_slot, vec3& r_lo, vec3& r_hi);
void rt_bvh_node_box(const RtBvhNode& p_node, vec3& r_lo, vec3& r_hi);
uint32_t rt_bvh_count(const RtBvhNode& p_node, uint32_t p_slot);
const char* rt_bvh_build(const std::vector<vec3>& p_lo, const std::vector<vec3>& p_hi, uint32_t p_leaf, uint32_t p_max_leaf, uint32_t p_item_base, uint32_t p_node_base, RtBvhResult& r_out);

}
