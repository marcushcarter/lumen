#include <core/rendering/frame_data.h>

namespace hh {

void FrameData::reset()
{
    instances_scratch.clear();
    skins_scratch.clear();
    candidates.clear();
    candidate_count = 0;
    skin_jobs.clear();
    transforms_scratch.clear();
    instance_count = 0;
    meshlet_ref_capacity = 0;
    skin_work_capacity = 0;
    player_instance = UINT32_MAX;
}

bool FrameData::skin_vertex_alloc(EntityCache& r_cache, uint32_t p_count)
{
    if (r_cache.skin_slot != UINT32_MAX && r_cache.skin_vertex_size == p_count) return false;
    if (r_cache.skin_vertex_base != UINT32_MAX) skin_vertex_free.push_back(uvec2(r_cache.skin_vertex_base, r_cache.skin_vertex_size));
    r_cache.skin_vertex_base = UINT32_MAX;
    r_cache.skin_vertex_size = 0;
    if (r_cache.skin_slot == UINT32_MAX) {
        if (!skin_slot_free.empty()) {
            r_cache.skin_slot = skin_slot_free.back();
            skin_slot_free.pop_back();
        } else if (skin_slot_top < MAX_SKINNED_INSTANCES) {
            r_cache.skin_slot = skin_slot_top++;
        } else {
            return true;
        }
    }
    for (size_t i = 0; i < skin_vertex_free.size(); ++i) {
        if (skin_vertex_free[i].y != p_count) continue;
        r_cache.skin_vertex_base = skin_vertex_free[i].x;
        skin_vertex_free[i] = skin_vertex_free.back();
        skin_vertex_free.pop_back();
        break;
    }
    if (r_cache.skin_vertex_base == UINT32_MAX && skin_vertex_top + p_count <= MAX_SKIN_VERTICES) {
        r_cache.skin_vertex_base = skin_vertex_top;
        skin_vertex_top += p_count;
    }
    if (r_cache.skin_vertex_base == UINT32_MAX) return true;
    r_cache.skin_vertex_size = p_count;
    return true;
}

uint32_t FrameData::joint_alloc(uint32_t p_count)
{
    for (size_t i = 0; i < joint_free.size(); ++i) {
        if (joint_free[i].y != p_count) continue;
        const uint32_t base = joint_free[i].x;
        joint_free[i] = joint_free.back();
        joint_free.pop_back();
        return base;
    }
    if (joint_top + p_count > MAX_SKIN_JOINTS) {
        joint_reset = true;
        return UINT32_MAX;
    }
    const uint32_t base = joint_top;
    joint_top += p_count;
    return base;
}

void FrameData::joint_release(EntityCache& r_cache)
{
    if (r_cache.joint_base != UINT32_MAX) joint_free.push_back(uvec2(r_cache.joint_base, r_cache.joint_size));
    r_cache.joint_base = UINT32_MAX;
    r_cache.joint_size = 0;
    for (uint32_t k = 0; k < JOINT_FRAMES; ++k) r_cache.written_curr[k] = r_cache.written_prev[k] = UINT64_MAX;
    if (r_cache.skin_vertex_base != UINT32_MAX) skin_vertex_free.push_back(uvec2(r_cache.skin_vertex_base, r_cache.skin_vertex_size));
    if (r_cache.skin_slot != UINT32_MAX) skin_slot_free.push_back(r_cache.skin_slot);
    r_cache.skin_vertex_base = UINT32_MAX;
    r_cache.skin_vertex_size = 0;
    r_cache.skin_slot = UINT32_MAX;
}

void FrameData::joint_clear()
{
    for (EntityCache& c : entity_cache) {
        c.joint_base = UINT32_MAX;
        c.joint_size = 0;
        for (uint32_t k = 0; k < JOINT_FRAMES; ++k) c.written_curr[k] = c.written_prev[k] = UINT64_MAX;
        c.skin_vertex_base = UINT32_MAX;
        c.skin_vertex_size = 0;
        c.skin_slot = UINT32_MAX;
    }
    joint_free.clear();
    joint_top = 0;
    skin_vertex_free.clear();
    skin_vertex_top = 0;
    skin_slot_free.clear();
    skin_slot_top = 0;
    joint_reset = false;
}

}
