#include <core/assets/lmesh.h>
#include <core/assets/rt_bvh.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace lumen {

static size_t _align4(size_t p_v)
{
    return (p_v + 3) & ~(size_t)3;
}

size_t lmesh_rt_bytes(const LMeshRtHeader& p_header, bool p_skinned)
{
    size_t bytes = sizeof(LMeshRtHeader);
    bytes += (size_t)p_header.lod_count * sizeof(LMeshRtLod);
    bytes += (size_t)p_header.vertex_count * (sizeof(i16vec4) + sizeof(VertexAttributes) + (p_skinned ? sizeof(SkinVertex) : 0));
    bytes += p_header.index_bytes;
    bytes += _align4((size_t)p_header.tri_count * p_header.slot_width);
    bytes += (size_t)p_header.node_count * sizeof(RtBvhNode);
    bytes += (size_t)p_header.level_count * sizeof(uint32_t);
    return bytes;
}

static uint32_t _index(const uint8_t* p_data, uint32_t p_offset, bool p_16, uint32_t p_i)
{
    if (p_16) {
        uint16_t v;
        std::memcpy(&v, p_data + p_offset + (size_t)p_i * 2, 2);
        return v;
    }
    uint32_t v;
    std::memcpy(&v, p_data + p_offset + (size_t)p_i * 4, 4);
    return v;
}

static constexpr uint32_t ERROR_SAMPLES = 16384;

static float _point_triangle_dist2(const vec3& p, const vec3& a, const vec3& b, const vec3& c)
{
    const vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return dot(ap, ap);
    const vec3 bp = p - b;
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return dot(bp, bp);
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        const vec3 q = a + ab * (d1 / (d1 - d3));
        return dot(p - q, p - q);
    }
    const vec3 cp = p - c;
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return dot(cp, cp);
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        const vec3 q = a + ac * (d2 / (d2 - d6));
        return dot(p - q, p - q);
    }
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        const vec3 q = b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
        return dot(p - q, p - q);
    }
    const float denom = 1.0f / (va + vb + vc);
    const vec3 q = a + ab * (vb * denom) + ac * (vc * denom);
    return dot(p - q, p - q);
}

static float _surface_error(const std::vector<vec3>& p_points, const std::vector<vec3>& p_positions, const std::vector<uint32_t>& p_indices, const std::vector<uint32_t>& p_tris)
{
    const uint32_t n = (uint32_t)p_tris.size();
    std::vector<vec3> lo(n), hi(n);
    for (uint32_t i = 0; i < n; i++) {
        const vec3& a = p_positions[p_indices[p_tris[i] * 3]];
        const vec3& b = p_positions[p_indices[p_tris[i] * 3 + 1]];
        const vec3& c = p_positions[p_indices[p_tris[i] * 3 + 2]];
        lo[i] = glm::min(a, glm::min(b, c));
        hi[i] = glm::max(a, glm::max(b, c));
    }
    RtBvhResult bvh;
    if (rt_bvh_build(lo, hi, LMESH_RT_LEAF_TRIS, LMESH_RT_MAX_LEAF_TRIS, 0, 0, bvh) || bvh.nodes.empty()) return FLT_MAX;

    float worst = 0.0f;
    std::vector<uint32_t> stack;
    for (const vec3& p : p_points) {
        float best = FLT_MAX;
        stack.assign(1, 0u);
        while (!stack.empty()) {
            const RtBvhNode& node = bvh.nodes[stack.back()];
            stack.pop_back();
            for (uint32_t s = 0; s < RT_BVH_WIDTH; s++) {
                if (node.child[s] == RT_BVH_NONE) continue;
                vec3 bl, bh;
                rt_bvh_child_box(node, s, bl, bh);
                const vec3 d = glm::max(glm::max(bl - p, p - bh), vec3(0.0f));
                if (dot(d, d) >= best) continue;
                const uint32_t count = rt_bvh_count(node, s);
                if (!count) {
                    stack.push_back(node.child[s]);
                    continue;
                }
                for (uint32_t i = node.child[s]; i < node.child[s] + count; i++) {
                    const uint32_t t = p_tris[bvh.order[i]];
                    best = std::min(best, _point_triangle_dist2(p, p_positions[p_indices[t * 3]], p_positions[p_indices[t * 3 + 1]], p_positions[p_indices[t * 3 + 2]]));
                }
            }
        }
        worst = std::max(worst, best);
    }
    return std::sqrt(worst);
}

const char* lmesh_rt_build(const LMeshSource& p_src, LMeshRtData& r_rt)
{
    r_rt = {};
    const uint32_t vertex_count = (uint32_t)p_src.positions.size();
    const bool skinned = !p_src.skin.empty();
    auto level_of = [&](uint32_t p_group) { return p_group == CLUSTER_GROUP_NONE ? 0u : p_src.groups[p_group].level; };

    for (const Cluster& c : p_src.clusters) {
        if (c.self_group != CLUSTER_GROUP_NONE && c.self_group >= p_src.groups.size()) return "cluster self_group out of range";
        if (c.parent_group != CLUSTER_GROUP_NONE && c.parent_group >= p_src.groups.size()) return "cluster parent_group out of range";
    }
    uint32_t max_level = 0;
    for (const ClusterGroup& g : p_src.groups) max_level = std::max(max_level, g.level);

    struct Cut {
        std::vector<uint32_t> tris;
        float error = 0.0f;
    };
    std::vector<Cut> all;
    if (p_src.clusters.empty()) {
        Cut cut;
        for (uint32_t t = 0; t < (uint32_t)p_src.indices.size() / 3; t++) cut.tris.push_back(t);
        all.push_back(std::move(cut));
    } else {
        for (uint32_t level = 0; level <= max_level; level++) {
            Cut cut;
            for (const Cluster& c : p_src.clusters) {
                if (level_of(c.self_group) > level) continue;
                if (c.parent_group != CLUSTER_GROUP_NONE && level_of(c.parent_group) <= level) continue;
                for (uint32_t i = 0; i < c.index_count; i += 3) cut.tris.push_back((c.index_base + i) / 3);
            }
            if (!cut.tris.empty()) all.push_back(std::move(cut));
        }
    }
    if (all.empty()) return "mesh has no ray tracing triangles";

    std::vector<Cut> cuts;
    if (all.size() == 1) {
        cuts.push_back(std::move(all[0]));
    } else {
        std::vector<vec3> source(vertex_count);
        for (uint32_t v = 0; v < vertex_count; v++) source[v] = p_src.pos_min + vec3(p_src.positions[v].position) / 65535.0f * p_src.pos_extent;
        std::vector<uint8_t> mark(vertex_count, 0);
        std::vector<uint32_t> lod0_vertices;
        for (uint32_t t : all[0].tris) {
            for (uint32_t j = 0; j < 3; j++) {
                const uint32_t v = p_src.indices[t * 3 + j];
                if (!mark[v]) {
                    mark[v] = 1;
                    lod0_vertices.push_back(v);
                }
            }
        }
        std::vector<vec3> samples;
        const size_t step = std::max<size_t>(1, lod0_vertices.size() / ERROR_SAMPLES);
        for (size_t i = 0; i < lod0_vertices.size(); i += step) samples.push_back(source[lod0_vertices[i]]);

        for (size_t k = 1; k < all.size(); k++) all[k].error = _surface_error(samples, source, p_src.indices, all[k].tris);
        all[0].error = 0.0f;

        const float radius = std::max(p_src.bounds_sphere.w, 1e-6f);
        const size_t base = all[1].error <= radius * LMESH_RT_BASE_ERROR ? 1 : 0;
        cuts.push_back(std::move(all[base]));
        for (size_t k = base + 1; k < all.size() && cuts.size() < LMESH_RT_MAX_LODS; k++) {
            if ((float)all[k].tris.size() <= LMESH_RT_MIN_REDUCTION * (float)cuts.back().tris.size()) cuts.push_back(std::move(all[k]));
        }
        for (size_t k = 1; k < cuts.size(); k++) cuts[k].error = std::max(cuts[k].error, cuts[k - 1].error);
    }

    std::vector<uint32_t> remap(vertex_count, RT_BVH_NONE);
    std::vector<uint32_t> used;
    std::vector<uint32_t> prefix(cuts.size(), 0);
    for (int k = (int)cuts.size() - 1; k >= 0; k--) {
        for (uint32_t t : cuts[k].tris) {
            for (uint32_t j = 0; j < 3; j++) {
                const uint32_t v = p_src.indices[t * 3 + j];
                if (remap[v] == RT_BVH_NONE) {
                    remap[v] = (uint32_t)used.size();
                    used.push_back(v);
                }
            }
        }
        prefix[k] = (uint32_t)used.size();
    }

    const vec3 center = p_src.pos_min + p_src.pos_extent * 0.5f;
    const vec3 half = glm::max(p_src.pos_extent * 0.5f, vec3(1e-6f));
    std::vector<vec3> quant(used.size());
    r_rt.positions.resize(used.size());
    r_rt.attributes.resize(used.size());
    if (skinned) r_rt.skin.resize(used.size());
    for (uint32_t i = 0; i < (uint32_t)used.size(); i++) {
        const uint32_t v = used[i];
        const vec3 p = p_src.pos_min + vec3(p_src.positions[v].position) / 65535.0f * p_src.pos_extent;
        const vec3 q = glm::clamp((p - center) / half, vec3(-1.0f), vec3(1.0f));
        const i16vec4 s((int16_t)std::lround(q.x * 32767.0f), (int16_t)std::lround(q.y * 32767.0f), (int16_t)std::lround(q.z * 32767.0f), 0);
        r_rt.positions[i] = s;
        quant[i] = vec3(s.x, s.y, s.z) / 32767.0f;
        r_rt.attributes[i] = p_src.attributes[v];
        if (skinned) r_rt.skin[i] = p_src.skin[v];
    }

    const uint32_t slot_width = p_src.slot_count <= 1 ? 0u : (p_src.slot_count <= 256 ? 1u : (p_src.slot_count <= 65536 ? 2u : 4u));
    std::vector<vec3> lo, hi;
    RtBvhResult bvh;
    for (uint32_t k = 0; k < (uint32_t)cuts.size(); k++) {
        const std::vector<uint32_t>& tris = cuts[k].tris;
        const uint32_t n = (uint32_t)tris.size();
        lo.resize(n);
        hi.resize(n);
        for (uint32_t i = 0; i < n; i++) {
            const vec3 a = quant[remap[p_src.indices[tris[i] * 3]]];
            const vec3 b = quant[remap[p_src.indices[tris[i] * 3 + 1]]];
            const vec3 c = quant[remap[p_src.indices[tris[i] * 3 + 2]]];
            lo[i] = glm::min(a, glm::min(b, c));
            hi[i] = glm::max(a, glm::max(b, c));
        }
        if (const char* why = rt_bvh_build(lo, hi, LMESH_RT_LEAF_TRIS, LMESH_RT_MAX_LEAF_TRIS, 0, 0, bvh)) return why;

        LMeshRtLod lod{};
        lod.vertex_count = prefix[k];
        lod.tri_first = k ? r_rt.lods.back().tri_first + r_rt.lods.back().tri_count : 0u;
        lod.tri_count = n;
        lod.index16 = prefix[k] <= 65536 ? 1u : 0u;
        lod.index_offset = (uint32_t)r_rt.indices.size();
        lod.node_first = (uint32_t)r_rt.nodes.size();
        lod.node_count = (uint32_t)bvh.nodes.size();
        lod.level_first = (uint32_t)r_rt.levels.size();
        lod.level_count = (uint32_t)bvh.levels.size() - 1;
        lod.error = cuts[k].error;
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t t = tris[bvh.order[i]];
            for (uint32_t j = 0; j < 3; j++) {
                const uint32_t v = remap[p_src.indices[t * 3 + j]];
                if (lod.index16) {
                    const uint16_t s = (uint16_t)v;
                    r_rt.indices.insert(r_rt.indices.end(), (const uint8_t*)&s, (const uint8_t*)&s + 2);
                } else {
                    r_rt.indices.insert(r_rt.indices.end(), (const uint8_t*)&v, (const uint8_t*)&v + 4);
                }
            }
            const uint32_t slot = t < p_src.tri_slots.size() ? p_src.tri_slots[t] : 0u;
            for (uint32_t b = 0; b < slot_width; b++) r_rt.slots.push_back((uint8_t)(slot >> (8 * b)));
        }
        r_rt.indices.resize(_align4(r_rt.indices.size()), 0);
        r_rt.nodes.insert(r_rt.nodes.end(), bvh.nodes.begin(), bvh.nodes.end());
        r_rt.levels.insert(r_rt.levels.end(), bvh.levels.begin(), bvh.levels.end());
        r_rt.lods.push_back(lod);
    }
    r_rt.slots.resize(_align4(r_rt.slots.size()), 0);

    LMeshRtHeader& h = r_rt.header;
    h.lod_count = (uint32_t)r_rt.lods.size();
    h.vertex_count = (uint32_t)r_rt.positions.size();
    h.tri_count = r_rt.lods.back().tri_first + r_rt.lods.back().tri_count;
    h.node_count = (uint32_t)r_rt.nodes.size();
    h.level_count = (uint32_t)r_rt.levels.size();
    h.index_bytes = (uint32_t)r_rt.indices.size();
    h.slot_width = slot_width;
    h.center = center;
    h.half_extent = half;
    return nullptr;
}

template <class T>
static void _put(std::vector<uint8_t>& r_out, const T* p_data, size_t p_count)
{
    if (p_count == 0) return;
    const size_t at = r_out.size();
    r_out.resize(at + p_count * sizeof(T));
    std::memcpy(r_out.data() + at, p_data, p_count * sizeof(T));
}

template <class T>
static bool _take(const uint8_t* p_data, size_t p_size, size_t& r_at, std::vector<T>& r_out, size_t p_count)
{
    const size_t n = p_count * sizeof(T);
    if (r_at + n > p_size || r_at + n < r_at) return false;
    r_out.resize(p_count);
    if (n) std::memcpy(r_out.data(), p_data + r_at, n);
    r_at += n;
    return true;
}

void lmesh_rt_append(std::vector<uint8_t>& r_out, const LMeshRtData& p_rt, bool p_skinned)
{
    if (p_rt.empty()) return;
    _put(r_out, &p_rt.header, 1);
    _put(r_out, p_rt.lods.data(), p_rt.lods.size());
    _put(r_out, p_rt.positions.data(), p_rt.positions.size());
    _put(r_out, p_rt.attributes.data(), p_rt.attributes.size());
    if (p_skinned) _put(r_out, p_rt.skin.data(), p_rt.skin.size());
    _put(r_out, p_rt.indices.data(), p_rt.indices.size());
    _put(r_out, p_rt.slots.data(), p_rt.slots.size());
    _put(r_out, p_rt.nodes.data(), p_rt.nodes.size());
    _put(r_out, p_rt.levels.data(), p_rt.levels.size());
}

static const char* _validate(const LMeshRtData& p_rt)
{
    const LMeshRtHeader& h = p_rt.header;
    for (const LMeshRtLod& l : p_rt.lods) {
        if (l.vertex_count > h.vertex_count || (uint64_t)l.tri_first + l.tri_count > h.tri_count || (uint64_t)l.node_first + l.node_count > h.node_count || (uint64_t)l.level_first + l.level_count + 1 > h.level_count) return "ray tracing LOD out of range";
        if (l.tri_count == 0 || l.node_count == 0 || l.level_count == 0 || l.level_count > RT_BVH_MAX_LEVELS) return "ray tracing LOD is empty";
        if ((l.index_offset & 3u) || (uint64_t)l.index_offset + (uint64_t)l.tri_count * 3 * (l.index16 ? 2 : 4) > h.index_bytes) return "ray tracing indices out of range";
        for (uint32_t i = 0; i < l.tri_count * 3; i++) {
            if (_index(p_rt.indices.data(), l.index_offset, l.index16 != 0, i) >= l.vertex_count) return "ray tracing index out of range";
        }
        for (uint32_t n = l.node_first; n < l.node_first + l.node_count; n++) {
            const RtBvhNode& node = p_rt.nodes[n];
            for (uint32_t s = 0; s < RT_BVH_WIDTH; s++) {
                if (node.child[s] == RT_BVH_NONE) continue;
                const uint32_t count = rt_bvh_count(node, s);
                const bool bad = count ? (uint64_t)node.child[s] + count > l.tri_count : node.child[s] >= l.node_count;
                if (bad) return "ray tracing node out of range";
            }
        }
        if (p_rt.levels[l.level_first + l.level_count] != l.node_count) return "ray tracing levels disagree with the node count";
    }
    return nullptr;
}

const char* lmesh_rt_parse(const uint8_t* p_data, size_t p_size, bool p_skinned, LMeshRtData& r_rt)
{
    r_rt = {};
    if (p_size == 0) return nullptr;
    if (p_size < sizeof(LMeshRtHeader)) return "truncated ray tracing section";
    LMeshRtHeader h;
    std::memcpy(&h, p_data, sizeof(h));
    if (h.lod_count == 0 || h.lod_count > LMESH_RT_MAX_LODS || h.vertex_count > (1u << 26) || h.tri_count > (1u << 27) || h.node_count > (1u << 27) || h.level_count > LMESH_RT_MAX_LODS * (RT_BVH_MAX_LEVELS + 1) || h.slot_width > 4 || h.slot_width == 3) return "ray tracing counts out of range";
    if (lmesh_rt_bytes(h, p_skinned) != p_size) return "ray tracing section size mismatch";
    size_t at = sizeof(LMeshRtHeader);
    bool ok = _take(p_data, p_size, at, r_rt.lods, h.lod_count)
        && _take(p_data, p_size, at, r_rt.positions, h.vertex_count)
        && _take(p_data, p_size, at, r_rt.attributes, h.vertex_count);
    if (ok && p_skinned) ok = _take(p_data, p_size, at, r_rt.skin, h.vertex_count);
    ok = ok && _take(p_data, p_size, at, r_rt.indices, h.index_bytes)
        && _take(p_data, p_size, at, r_rt.slots, _align4((size_t)h.tri_count * h.slot_width))
        && _take(p_data, p_size, at, r_rt.nodes, h.node_count)
        && _take(p_data, p_size, at, r_rt.levels, h.level_count);
    if (!ok) {
        r_rt = {};
        return "truncated ray tracing section";
    }
    r_rt.header = h;
    if (const char* why = _validate(r_rt)) {
        r_rt = {};
        return why;
    }
    return nullptr;
}

}
