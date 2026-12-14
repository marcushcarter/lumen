#include <editor/assets/import/proxy_cooker.h>
#include <editor/assets/import/sdf_cooker.h>
#include <editor/assets/import/asset_import_tracker.h>
#include <core/assets/lmesh.h>
#include <meshoptimizer.h>
#include <algorithm>
#include <iterator>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace lumen {

struct ProxyWeldKey
{
    vec3 position;
    i16vec2 normal;
    uint32_t slot;
    u8vec4 joints;
    u8vec4 weights;
};

static_assert(sizeof(ProxyWeldKey) == 28, "weld key must have no padding");

static vec3 _oct_decode(i16vec2 p_n)
{
    const vec2 e = glm::clamp(vec2(p_n) / 32767.0f, -1.0f, 1.0f);
    vec3 v(e.x, e.y, 1.0f - std::abs(e.x) - std::abs(e.y));
    if (v.z < 0.0f) {
        const vec2 w = (1.0f - glm::abs(vec2(v.y, v.x))) * vec2(v.x >= 0.0f ? 1.0f : -1.0f, v.y >= 0.0f ? 1.0f : -1.0f);
        v.x = w.x;
        v.y = w.y;
    }
    const float l = glm::length(v);
    return l > 1e-6f ? v / l : vec3(0.0f, 0.0f, 1.0f);
}

struct ProxyBuildTri
{
    vec3 min;
    vec3 max;
    vec3 center;
};

struct ProxyBinNode
{
    vec3 min;
    uint32_t a;
    vec3 max;
    uint32_t b;
};

struct ProxyBvhBuilder
{
    const std::vector<ProxyBuildTri>& tris;
    std::vector<uint32_t> order;
    std::vector<ProxyBinNode> nodes;
    uint32_t max_depth = 0;

    explicit ProxyBvhBuilder(const std::vector<ProxyBuildTri>& p_tris) : tris(p_tris) {}

    static float area(const vec3& p_min, const vec3& p_max) {
        const vec3 d = glm::max(p_max - p_min, vec3(0.0f));
        return d.x * d.y + d.y * d.z + d.z * d.x;
    }

    uint32_t build(uint32_t p_first, uint32_t p_count, uint32_t p_depth) {
        max_depth = std::max(max_depth, p_depth + 1);
        const uint32_t index = (uint32_t)nodes.size();
        nodes.push_back({});
        vec3 lo(FLT_MAX), hi(-FLT_MAX), c_lo(FLT_MAX), c_hi(-FLT_MAX);
        for (uint32_t i = p_first; i < p_first + p_count; i++) {
            const ProxyBuildTri& t = tris[order[i]];
            lo = glm::min(lo, t.min);
            hi = glm::max(hi, t.max);
            c_lo = glm::min(c_lo, t.center);
            c_hi = glm::max(c_hi, t.center);
        }
        nodes[index].min = lo;
        nodes[index].max = hi;

        uint32_t split = 0;
        if (p_count > ProxyCooker::LEAF_TRIS) split = p_depth < ProxyCooker::SAH_MAX_DEPTH ? _sah_split(p_first, p_count, c_lo, c_hi, lo, hi) : _median_split(p_first, p_count, c_hi - c_lo);
        if (split == 0) {
            nodes[index].a = p_first;
            nodes[index].b = p_count;
            return index;
        }

        build(p_first, split, p_depth + 1);
        const uint32_t right = build(p_first + split, p_count - split, p_depth + 1);
        nodes[index].a = right;
        nodes[index].b = 0;
        return index;
    }

    uint32_t _median_split(uint32_t p_first, uint32_t p_count, const vec3& p_extent) {
        const int axis = p_extent.x >= p_extent.y && p_extent.x >= p_extent.z ? 0 : (p_extent.y >= p_extent.z ? 1 : 2);
        const uint32_t half = p_count / 2;
        std::nth_element(order.begin() + p_first, order.begin() + p_first + half, order.begin() + p_first + p_count, [&](uint32_t p_a, uint32_t p_b) { return tris[p_a].center[axis] < tris[p_b].center[axis]; });
        return half;
    }

    uint32_t _sah_split(uint32_t p_first, uint32_t p_count, const vec3& p_c_lo, const vec3& p_c_hi, const vec3& p_lo, const vec3& p_hi) {
        constexpr uint32_t BINS = ProxyCooker::SAH_BINS;
        const vec3 extent = p_c_hi - p_c_lo;
        float best_cost = FLT_MAX;
        int best_axis = -1;
        uint32_t best_bin = 0;
        for (int axis = 0; axis < 3; axis++) {
            if (extent[axis] <= 1e-9f) continue;
            vec3 b_lo[BINS], b_hi[BINS];
            uint32_t b_n[BINS] = {};
            for (uint32_t b = 0; b < BINS; b++) { b_lo[b] = vec3(FLT_MAX); b_hi[b] = vec3(-FLT_MAX); }
            const float scale = (float)BINS / extent[axis];
            for (uint32_t i = p_first; i < p_first + p_count; i++) {
                const ProxyBuildTri& t = tris[order[i]];
                const uint32_t b = std::min(BINS - 1, (uint32_t)((t.center[axis] - p_c_lo[axis]) * scale));
                b_n[b]++;
                b_lo[b] = glm::min(b_lo[b], t.min);
                b_hi[b] = glm::max(b_hi[b], t.max);
            }
            float right_area[BINS];
            uint32_t right_n[BINS];
            vec3 r_lo(FLT_MAX), r_hi(-FLT_MAX);
            uint32_t rn = 0;
            for (uint32_t b = BINS - 1; b > 0; b--) {
                r_lo = glm::min(r_lo, b_lo[b]);
                r_hi = glm::max(r_hi, b_hi[b]);
                rn += b_n[b];
                right_area[b] = area(r_lo, r_hi);
                right_n[b] = rn;
            }
            vec3 l_lo(FLT_MAX), l_hi(-FLT_MAX);
            uint32_t ln = 0;
            for (uint32_t b = 0; b + 1 < BINS; b++) {
                l_lo = glm::min(l_lo, b_lo[b]);
                l_hi = glm::max(l_hi, b_hi[b]);
                ln += b_n[b];
                if (ln == 0 || right_n[b + 1] == 0) continue;
                const float cost = area(l_lo, l_hi) * (float)ln + right_area[b + 1] * (float)right_n[b + 1];
                if (cost < best_cost) {
                    best_cost = cost;
                    best_axis = axis;
                    best_bin = b;
                }
            }
        }

        const float leaf_cost = area(p_lo, p_hi) * (float)p_count;
        const bool must_split = p_count > ProxyCooker::LEAF_TRIS * 4;
        if (best_axis < 0 || (best_cost >= leaf_cost && !must_split)) {
            if (!must_split) return 0;
            return _median_split(p_first, p_count, extent);
        }

        const float scale = (float)BINS / extent[best_axis];
        const auto mid = std::partition(order.begin() + p_first, order.begin() + p_first + p_count, [&](uint32_t p_t) {
            const uint32_t b = std::min(BINS - 1, (uint32_t)((tris[p_t].center[best_axis] - p_c_lo[best_axis]) * scale));
            return b <= best_bin;
        });
        const uint32_t split = (uint32_t)(mid - (order.begin() + p_first));
        return split > 0 && split < p_count ? split : p_count / 2;
    }
};

uint32_t ProxyCooker::budget(float p_area)
{
    return (uint32_t)std::clamp(p_area * BUDGET_TRIS_PER_SQUARE_METER, (float)MIN_BUDGET_TRIS, (float)MAX_TRIS);
}

static int32_t _proxy_exponent(float p_extent)
{
    if (p_extent <= 0.0f) return -LMESH_PROXY_EXPONENT_BIAS + 1;
    int32_t e = (int32_t)std::ceil(std::log2(p_extent / 255.0f));
    e = std::clamp(e, -LMESH_PROXY_EXPONENT_BIAS + 1, LMESH_PROXY_EXPONENT_BIAS);
    while (e < LMESH_PROXY_EXPONENT_BIAS && p_extent / std::ldexp(1.0f, e) > 255.0f) e++;
    return e;
}

struct ProxyWideBuilder
{
    const std::vector<ProxyBinNode>& bin;
    std::vector<LMeshProxyNode> nodes;
    std::vector<uint32_t> depth;
    uint32_t max_depth = 0;

    explicit ProxyWideBuilder(const std::vector<ProxyBinNode>& p_bin) : bin(p_bin) {}

    uint32_t build(uint32_t p_bin, uint32_t p_depth) {
        const uint32_t index = (uint32_t)nodes.size();
        nodes.push_back({});
        depth.push_back(p_depth);
        max_depth = std::max(max_depth, p_depth + 1);

        uint32_t kids[LMESH_PROXY_WIDTH];
        uint32_t count = 0;
        if (bin[p_bin].b != 0) {
            kids[count++] = p_bin;
        } else {
            kids[count++] = p_bin + 1;
            kids[count++] = bin[p_bin].a;
            while (count < LMESH_PROXY_WIDTH) {
                int best = -1;
                float best_area = -1.0f;
                for (uint32_t k = 0; k < count; k++) {
                    if (bin[kids[k]].b != 0) continue;
                    const float a = ProxyBvhBuilder::area(bin[kids[k]].min, bin[kids[k]].max);
                    if (a > best_area) {
                        best_area = a;
                        best = (int)k;
                    }
                }
                if (best < 0) break;
                const uint32_t expand = kids[best];
                kids[best] = expand + 1;
                kids[count++] = bin[expand].a;
            }
        }

        vec3 lo(FLT_MAX), hi(-FLT_MAX);
        for (uint32_t k = 0; k < count; k++) {
            lo = glm::min(lo, bin[kids[k]].min);
            hi = glm::max(hi, bin[kids[k]].max);
        }
        int32_t e[3];
        vec3 scale;
        for (int axis = 0; axis < 3; axis++) {
            e[axis] = _proxy_exponent(hi[axis] - lo[axis]);
            scale[axis] = std::ldexp(1.0f, e[axis]);
        }
        LMeshProxyNode n{};
        n.origin = lo;
        n.exponents = (uint32_t)(e[0] + LMESH_PROXY_EXPONENT_BIAS) | ((uint32_t)(e[1] + LMESH_PROXY_EXPONENT_BIAS) << 8) | ((uint32_t)(e[2] + LMESH_PROXY_EXPONENT_BIAS) << 16);
        uint32_t* q_lo[3] = { &n.lo_x, &n.lo_y, &n.lo_z };
        uint32_t* q_hi[3] = { &n.hi_x, &n.hi_y, &n.hi_z };
        for (uint32_t k = 0; k < LMESH_PROXY_WIDTH; k++) {
            for (int axis = 0; axis < 3; axis++) {
                uint32_t ql = 255, qh = 0;
                if (k < count) {
                    ql = (uint32_t)std::clamp(std::floor((bin[kids[k]].min[axis] - lo[axis]) / scale[axis]), 0.0f, 255.0f);
                    qh = (uint32_t)std::clamp(std::ceil((bin[kids[k]].max[axis] - lo[axis]) / scale[axis]), 0.0f, 255.0f);
                }
                *q_lo[axis] |= ql << (8 * k);
                *q_hi[axis] |= qh << (8 * k);
            }
        }
        nodes[index] = n;
        for (uint32_t k = 0; k < count; k++) {
            const ProxyBinNode& b = bin[kids[k]];
            const uint32_t child = b.b != 0 ? lmesh_proxy_leaf(b.a, b.b) : build(kids[k], p_depth + 1);
            nodes[index].child[k] = child;
        }
        return index;
    }
};

static bool _ray_hits_tri(const vec3& p_o, const vec3& p_d, const vec3& p_a, const vec3& p_b, const vec3& p_c)
{
    const vec3 e1 = p_b - p_a;
    const vec3 e2 = p_c - p_a;
    const vec3 pv = glm::cross(p_d, e2);
    const float det = glm::dot(e1, pv);
    if (std::abs(det) < 1e-20f) return false;
    const float inv = 1.0f / det;
    const vec3 tv = p_o - p_a;
    const float u = glm::dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    const vec3 qv = glm::cross(tv, e1);
    const float v = glm::dot(p_d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    return glm::dot(e2, qv) * inv > 0.0f;
}

static bool _ray_box(const vec3& p_o, const vec3& p_inv, const vec3& p_lo, const vec3& p_hi)
{
    const vec3 t0 = (p_lo - p_o) * p_inv;
    const vec3 t1 = (p_hi - p_o) * p_inv;
    const vec3 tn = glm::min(t0, t1);
    const vec3 tf = glm::max(t0, t1);
    return std::max(std::max(tn.x, tn.y), std::max(tn.z, 0.0f)) <= std::min(std::min(tf.x, tf.y), tf.z);
}

static bool _ray_blocked(const ProxyBvhBuilder& p_bvh, const std::vector<vec3>& p_corners, uint32_t p_skip, const vec3& p_o, const vec3& p_d)
{
    const vec3 inv = 1.0f / glm::max(glm::abs(p_d), vec3(1e-20f)) * glm::sign(p_d + vec3(1e-30f));
    uint32_t stack[64];
    uint32_t sp = 0;
    stack[sp++] = 0;
    while (sp) {
        const uint32_t index = stack[--sp];
        const ProxyBinNode& n = p_bvh.nodes[index];
        if (!_ray_box(p_o, inv, n.min, n.max)) continue;
        if (n.b != 0) {
            for (uint32_t k = n.a; k < n.a + n.b; k++) {
                const uint32_t t = p_bvh.order[k];
                if (t == p_skip) continue;
                if (_ray_hits_tri(p_o, p_d, p_corners[t * 3], p_corners[t * 3 + 1], p_corners[t * 3 + 2])) return true;
            }
            continue;
        }
        if (sp + 2 > 64) return true;
        stack[sp++] = n.a;
        stack[sp++] = index + 1;
    }
    return false;
}

static std::vector<bool> _visible_tris(const std::vector<ProxyBuildTri>& p_tris, const std::vector<vec3>& p_corners, float p_radius)
{
    const uint32_t count = (uint32_t)p_tris.size();
    ProxyBvhBuilder bvh(p_tris);
    bvh.order.resize(count);
    for (uint32_t t = 0; t < count; t++) bvh.order[t] = t;
    bvh.build(0, count, 0);

    std::vector<vec3> dirs(ProxyCooker::INTERIOR_DIRECTIONS);
    const float golden = 2.39996323f;
    for (uint32_t i = 0; i < ProxyCooker::INTERIOR_DIRECTIONS; i++) {
        const float y = 1.0f - 2.0f * ((float)i + 0.5f) / (float)ProxyCooker::INTERIOR_DIRECTIONS;
        const float r = std::sqrt(std::max(0.0f, 1.0f - y * y));
        dirs[i] = vec3(std::cos(golden * (float)i) * r, y, std::sin(golden * (float)i) * r);
    }

    const float offset = std::max(p_radius, 1e-3f) * ProxyCooker::INTERIOR_OFFSET;
    std::vector<bool> visible(count, false);
    for (uint32_t t = 0; t < count; t++) {
        const vec3& a = p_corners[t * 3];
        const vec3& b = p_corners[t * 3 + 1];
        const vec3& c = p_corners[t * 3 + 2];
        const vec3 cr = glm::cross(b - a, c - a);
        const float len = glm::length(cr);
        if (len < 1e-20f) continue;
        const vec3 normal = cr / len;
        const vec3 points[] = {
            (a + b + c) / 3.0f,
            a * 0.6f + b * 0.2f + c * 0.2f, a * 0.2f + b * 0.6f + c * 0.2f, a * 0.2f + b * 0.2f + c * 0.6f,
            a * 0.9f + b * 0.05f + c * 0.05f, a * 0.05f + b * 0.9f + c * 0.05f, a * 0.05f + b * 0.05f + c * 0.9f,
            a * 0.45f + b * 0.45f + c * 0.1f, a * 0.1f + b * 0.45f + c * 0.45f, a * 0.45f + b * 0.1f + c * 0.45f,
        };
        for (uint32_t p = 0; p < std::size(points) && !visible[t]; p++) {
            for (float side : { 1.0f, -1.0f }) {
                const vec3 o = points[p] + normal * (side * offset);
                for (const vec3& d : dirs) {
                    if (glm::dot(d, normal) * side <= 0.0f) continue;
                    if (!_ray_blocked(bvh, p_corners, t, o, d)) {
                        visible[t] = true;
                        break;
                    }
                }
                if (visible[t]) break;
            }
        }
    }
    return visible;
}

static std::vector<uint32_t> _build_level(const std::vector<ProxyWeldKey>& welded, const std::vector<vec3>& positions, std::vector<uint32_t> simplified, bool skinned, ProxyCooker::Stats& r_stats)
{
    const size_t welded_count = welded.size();
    constexpr uint32_t LEAF_TRIS = ProxyCooker::LEAF_TRIS;
    std::vector<uint32_t> used(welded_count, UINT32_MAX);
    std::vector<uint32_t> vertex_of;
    for (uint32_t& i : simplified) {
        if (used[i] == UINT32_MAX) {
            used[i] = (uint32_t)vertex_of.size();
            vertex_of.push_back(i);
        }
        i = used[i];
    }
    if (vertex_of.size() > LMESH_PROXY_MAX_VERTS) return {};

    const uint32_t tri_count = (uint32_t)(simplified.size() / 3);
    std::vector<ProxyBuildTri> build_tris(tri_count);
    for (uint32_t t = 0; t < tri_count; t++) {
        const vec3& a = positions[vertex_of[simplified[t * 3 + 0]]];
        const vec3& b = positions[vertex_of[simplified[t * 3 + 1]]];
        const vec3& c = positions[vertex_of[simplified[t * 3 + 2]]];
        build_tris[t].min = glm::min(a, glm::min(b, c));
        build_tris[t].max = glm::max(a, glm::max(b, c));
        build_tris[t].center = (build_tris[t].min + build_tris[t].max) * 0.5f;
    }

    ProxyBvhBuilder bvh(build_tris);
    bvh.order.resize(tri_count);
    for (uint32_t t = 0; t < tri_count; t++) bvh.order[t] = t;
    bvh.nodes.reserve((size_t)tri_count * 2 / LEAF_TRIS + 1);
    bvh.build(0, tri_count, 0);

    ProxyWideBuilder wide(bvh.nodes);
    wide.nodes.reserve(bvh.nodes.size() / 2 + 1);
    wide.build(0, 0);

    LMeshProxyHeader h{};
    h.node_count = (uint32_t)wide.nodes.size();
    h.tri_count = tri_count;
    h.vertex_count = (uint32_t)vertex_of.size();
    h.node_offset = LMESH_PROXY_HEADER_WORDS;
    h.tri_offset = h.node_offset + h.node_count * LMESH_PROXY_NODE_WORDS;
    h.vertex_offset = h.tri_offset + h.tri_count * LMESH_PROXY_TRI_WORDS;
    uint32_t end = h.vertex_offset + h.vertex_count * LMESH_PROXY_VERTEX_WORDS;

    std::vector<uint32_t> refit;
    if (skinned) {
        const uint32_t levels = wide.max_depth;
        std::vector<std::vector<uint32_t>> by_level(levels);
        for (uint32_t node = 0; node < h.node_count; node++) by_level[levels - 1 - wide.depth[node]].push_back(node);
        refit.push_back(levels);
        uint32_t running = 0;
        for (uint32_t l = 0; l < levels; l++) {
            refit.push_back(running);
            running += (uint32_t)by_level[l].size();
        }
        refit.push_back(running);
        for (const std::vector<uint32_t>& level : by_level) refit.insert(refit.end(), level.begin(), level.end());
        h.skin_offset = end;
        end += h.vertex_count * LMESH_PROXY_SKIN_WORDS;
        h.refit_offset = end;
        end += (uint32_t)refit.size();
    }

    std::vector<uint32_t> words((size_t)end);
    std::memcpy(words.data(), &h, sizeof(h));
    std::memcpy(words.data() + h.node_offset, wide.nodes.data(), wide.nodes.size() * sizeof(LMeshProxyNode));
    for (uint32_t t = 0; t < tri_count; t++) {
        const uint32_t src = bvh.order[t];
        const uint32_t i0 = simplified[src * 3 + 0];
        const uint32_t i1 = simplified[src * 3 + 1];
        const uint32_t i2 = simplified[src * 3 + 2];
        const uint32_t slot = welded[vertex_of[i0]].slot;
        words[h.tri_offset + (size_t)t * LMESH_PROXY_TRI_WORDS + 0] = i0 | (i1 << 16);
        words[h.tri_offset + (size_t)t * LMESH_PROXY_TRI_WORDS + 1] = i2 | (slot << 16);
    }
    for (uint32_t v = 0; v < h.vertex_count; v++) {
        const ProxyWeldKey& k = welded[vertex_of[v]];
        LMeshProxyVertex pv{ k.position, (uint32_t)(uint16_t)k.normal.x | ((uint32_t)(uint16_t)k.normal.y << 16) };
        std::memcpy(words.data() + h.vertex_offset + (size_t)v * LMESH_PROXY_VERTEX_WORDS, &pv, sizeof(pv));
        if (skinned) {
            words[h.skin_offset + (size_t)v * LMESH_PROXY_SKIN_WORDS + 0] = (uint32_t)k.joints.x | ((uint32_t)k.joints.y << 8) | ((uint32_t)k.joints.z << 16) | ((uint32_t)k.joints.w << 24);
            words[h.skin_offset + (size_t)v * LMESH_PROXY_SKIN_WORDS + 1] = (uint32_t)k.weights.x | ((uint32_t)k.weights.y << 8) | ((uint32_t)k.weights.z << 16) | ((uint32_t)k.weights.w << 24);
        }
    }
    if (skinned) std::copy(refit.begin(), refit.end(), words.begin() + h.refit_offset);

    r_stats.tris = h.tri_count;
    r_stats.vertices = h.vertex_count;
    r_stats.nodes = h.node_count;
    r_stats.depth = wide.max_depth;
    return words;
}

static i16vec2 _oct_encode(vec3 n)
{
    const float s = std::abs(n.x) + std::abs(n.y) + std::abs(n.z);
    if (s > 0.0f) n /= s;
    vec2 e = vec2(n.x, n.y);
    if (n.z < 0.0f) e = (1.0f - glm::abs(vec2(e.y, e.x))) * vec2(e.x >= 0.0f ? 1.0f : -1.0f, e.y >= 0.0f ? 1.0f : -1.0f);
    e = glm::clamp(e, -1.0f, 1.0f);
    return i16vec2((int16_t)glm::round(e.x * 32767.0f), (int16_t)glm::round(e.y * 32767.0f));
}

static bool _remesh(const SdfCooker::Field& p_field, float p_cell, float p_radius, ProxyCooker::Source& r_out)
{
    const uint32_t stride = std::max(1u, (uint32_t)std::lround(p_cell / p_field.voxel));
    const uvec3 n = (p_field.dims - 1u) / stride + 1u;
    if (n.x < 2 || n.y < 2 || n.z < 2) return false;
    const float cell = p_field.voxel * (float)stride;
    const float iso = cell * ProxyCooker::REMESH_ISO_CELLS;
    const size_t fx = p_field.dims.x;
    const size_t fxy = (size_t)p_field.dims.x * p_field.dims.y;
    auto sample = [&](uvec3 p_g) { return (size_t)p_g.x * stride + (size_t)p_g.y * stride * fx + (size_t)p_g.z * stride * fxy; };
    auto value = [&](uvec3 p_g) { return p_field.dist[sample(p_g)] - iso; };
    auto position = [&](uvec3 p_g) { return p_field.origin + vec3(p_g) * cell; };
    auto plane = [&](uvec3 p_g, vec3& r_n, vec3& r_point) {
        const size_t i = sample(p_g);
        const vec3 p = position(p_g);
        const vec3 q = p_field.closest[i];
        vec3 f = p_field.face_normal[i];
        const float side = dot(p - q, f);
        if (side < 0.0f) f = -f;
        if (p_field.dist[i] < 0.0f) f = -f;
        r_n = f;
        r_point = q + f * iso;
    };
    const uvec3 cells = n - 1u;
    std::vector<int32_t> cell_vertex((size_t)cells.x * cells.y * cells.z, -1);
    auto cell_index = [&](uvec3 p_c) { return (size_t)p_c.x + (size_t)p_c.y * cells.x + (size_t)p_c.z * cells.x * cells.y; };
    static const uvec3 CORNER[8] = { {0,0,0}, {1,0,0}, {0,1,0}, {1,1,0}, {0,0,1}, {1,0,1}, {0,1,1}, {1,1,1} };
    static const uint32_t EDGE[12][2] = { {0,1}, {2,3}, {4,5}, {6,7}, {0,2}, {1,3}, {4,6}, {5,7}, {0,4}, {1,5}, {2,6}, {3,7} };
    r_out = {};
    uvec3 c;
    for (c.z = 0; c.z < cells.z; c.z++) {
        for (c.y = 0; c.y < cells.y; c.y++) {
            for (c.x = 0; c.x < cells.x; c.x++) {
                float v[8];
                uint32_t inside = 0;
                for (uint32_t k = 0; k < 8; k++) {
                    v[k] = value(c + CORNER[k]);
                    if (v[k] < 0.0f) inside++;
                }
                if (inside == 0 || inside == 8) continue;
                mat3 ata(0.0f);
                vec3 atb(0.0f);
                vec3 mass(0.0f);
                uint32_t count = 0;
                for (const auto& e : EDGE) {
                    const float a = v[e[0]], b = v[e[1]];
                    if ((a < 0.0f) == (b < 0.0f)) continue;
                    mass += glm::mix(position(c + CORNER[e[0]]), position(c + CORNER[e[1]]), a / (a - b));
                    count++;
                    for (uint32_t k = 0; k < 2; k++) {
                        vec3 pn, pp;
                        plane(c + CORNER[e[k]], pn, pp);
                        ata += glm::outerProduct(pn, pn);
                        atb += pn * dot(pn, pp);
                    }
                }
                mass /= (float)count;
                const float bias = ProxyCooker::REMESH_QEF_BIAS * (float)(count * 2);
                const mat3 m = ata + mat3(bias);
                vec3 x = mass;
                if (std::abs(glm::determinant(m)) > 1e-12f) x = glm::inverse(m) * (atb + mass * bias);
                const vec3 lo = position(c), hi = position(c + 1u);
                if (!std::isfinite(x.x) || !std::isfinite(x.y) || !std::isfinite(x.z)) x = mass;
                x = glm::clamp(x, lo, hi);
                const uvec3 g = glm::min(uvec3(glm::round((x - p_field.origin) / p_field.voxel)), p_field.dims - 1u);
                cell_vertex[cell_index(c)] = (int32_t)r_out.positions.size();
                r_out.positions.push_back(x);
                r_out.vertex_slots.push_back(p_field.slots[g.x + g.y * fx + g.z * fxy]);
            }
        }
    }
    if (r_out.positions.empty()) return false;
    std::vector<vec3> normals(r_out.positions.size(), vec3(0.0f));
    auto emit = [&](int32_t a, int32_t b, int32_t d, const vec3& p_out) {
        vec3 fn = cross(r_out.positions[b] - r_out.positions[a], r_out.positions[d] - r_out.positions[a]);
        if (dot(fn, p_out) < 0.0f) {
            std::swap(b, d);
            fn = -fn;
        }
        r_out.indices.insert(r_out.indices.end(), { (uint32_t)a, (uint32_t)b, (uint32_t)d });
        normals[a] += fn;
        normals[b] += fn;
        normals[d] += fn;
    };
    for (uint32_t axis = 0; axis < 3; axis++) {
        const uint32_t u = (axis + 1) % 3, w = (axis + 2) % 3;
        uvec3 p;
        for (p.z = 0; p.z < n.z; p.z++) {
            for (p.y = 0; p.y < n.y; p.y++) {
                for (p.x = 0; p.x < n.x; p.x++) {
                    if (p[axis] + 1 >= n[axis] || p[u] == 0 || p[w] == 0 || p[u] >= cells[u] || p[w] >= cells[w]) continue;
                    uvec3 q = p;
                    q[axis] += 1;
                    const float a = value(p);
                    const float b = value(q);
                    if ((a < 0.0f) == (b < 0.0f)) continue;
                    uvec3 c0 = p, c1 = p, c3 = p;
                    c0[u] -= 1; c0[w] -= 1;
                    c1[w] -= 1;
                    c3[u] -= 1;
                    const int32_t i0 = cell_vertex[cell_index(c0)];
                    const int32_t i1 = cell_vertex[cell_index(c1)];
                    const int32_t i2 = cell_vertex[cell_index(p)];
                    const int32_t i3 = cell_vertex[cell_index(c3)];
                    if (i0 < 0 || i1 < 0 || i2 < 0 || i3 < 0) continue;
                    vec3 out(0.0f);
                    out[axis] = b > a ? 1.0f : -1.0f;
                    emit(i0, i1, i2, out);
                    emit(i0, i2, i3, out);
                }
            }
        }
    }
    if (r_out.indices.empty()) return false;
    r_out.normals.resize(normals.size());
    for (size_t i = 0; i < normals.size(); i++) {
        const float len = glm::length(normals[i]);
        r_out.normals[i] = _oct_encode(len > 0.0f ? normals[i] / len : vec3(0.0f, 1.0f, 0.0f));
    }
    r_out.radius = p_radius;
    return true;
}

static void _edt_line(std::vector<float>& p_line, std::vector<float>& p_out, std::vector<int32_t>& p_v, std::vector<float>& p_z)
{
    const int32_t n = (int32_t)p_line.size();
    int32_t k = -1;
    for (int32_t q = 0; q < n; q++) {
        if (!std::isfinite(p_line[q])) continue;
        while (k >= 0) {
            const int32_t v = p_v[k];
            const float s = ((p_line[q] + (float)q * q) - (p_line[v] + (float)v * v)) / (2.0f * (float)(q - v));
            if (s > p_z[k]) break;
            k--;
        }
        k++;
        p_v[k] = q;
        p_z[k] = k == 0 ? -FLT_MAX : ((p_line[q] + (float)q * q) - (p_line[p_v[k - 1]] + (float)p_v[k - 1] * p_v[k - 1])) / (2.0f * (float)(q - p_v[k - 1]));
        p_z[k + 1] = FLT_MAX;
    }
    if (k < 0) {
        std::fill(p_out.begin(), p_out.end(), INFINITY);
        return;
    }
    int32_t j = 0;
    for (int32_t q = 0; q < n; q++) {
        while (p_z[j + 1] < (float)q) j++;
        const float d = (float)(q - p_v[j]);
        p_out[q] = d * d + p_line[p_v[j]];
    }
}

static void _close_field(SdfCooker::Field& r_field, float p_radius)
{
    const uvec3 d = r_field.dims;
    const size_t total = (size_t)d.x * d.y * d.z;
    if (total == 0 || p_radius < r_field.voxel * 0.5f) return;
    const size_t sx = 1, sy = d.x, sz = (size_t)d.x * d.y;
    std::vector<float> e2(total);
    for (size_t i = 0; i < total; i++) e2[i] = r_field.dist[i] >= p_radius ? 0.0f : INFINITY;
    const uint32_t longest = std::max(d.x, std::max(d.y, d.z));
    std::vector<float> line, out;
    std::vector<int32_t> v(longest + 1);
    std::vector<float> z(longest + 2);
    const uint32_t lens[3] = { d.x, d.y, d.z };
    const size_t strides[3] = { sx, sy, sz };
    for (uint32_t axis = 0; axis < 3; axis++) {
        const uint32_t len = lens[axis];
        const size_t stride = strides[axis];
        line.resize(len);
        out.resize(len);
        const uint32_t a = (axis + 1) % 3, b = (axis + 2) % 3;
        for (uint32_t j = 0; j < lens[b]; j++) {
            for (uint32_t i = 0; i < lens[a]; i++) {
                const size_t base = (size_t)i * strides[a] + (size_t)j * strides[b];
                for (uint32_t q = 0; q < len; q++) line[q] = e2[base + q * stride];
                _edt_line(line, out, v, z);
                for (uint32_t q = 0; q < len; q++) e2[base + q * stride] = out[q];
            }
        }
    }
    std::vector<float> closed(total);
    for (size_t i = 0; i < total; i++) {
        const float dist = r_field.dist[i];
        if (dist >= p_radius) {
            closed[i] = dist;
            continue;
        }
        const float edge = std::max(std::sqrt(e2[i]) - 0.5f, 0.0f) * r_field.voxel;
        closed[i] = std::min(p_radius - edge, dist);
    }
    const float changed = r_field.voxel * 0.25f;
    for (uint32_t zc = 0; zc < d.z; zc++) {
        for (uint32_t yc = 0; yc < d.y; yc++) {
            for (uint32_t xc = 0; xc < d.x; xc++) {
                const size_t i = xc * sx + yc * sy + zc * sz;
                if (closed[i] >= r_field.dist[i] - changed) continue;
                auto at = [&](uint32_t p_x, uint32_t p_y, uint32_t p_z) { return closed[p_x * sx + p_y * sy + p_z * sz]; };
                vec3 g(at(std::min(xc + 1, d.x - 1), yc, zc) - at(xc ? xc - 1 : 0, yc, zc), at(xc, std::min(yc + 1, d.y - 1), zc) - at(xc, yc ? yc - 1 : 0, zc), at(xc, yc, std::min(zc + 1, d.z - 1)) - at(xc, yc, zc ? zc - 1 : 0));
                const float len = glm::length(g);
                if (len <= 1e-6f) continue;
                g /= len;
                const vec3 p = r_field.origin + vec3(xc, yc, zc) * r_field.voxel;
                r_field.closest[i] = p - g * closed[i];
                r_field.face_normal[i] = g;
            }
        }
    }
    r_field.dist = std::move(closed);
}

static std::vector<uint8_t> _feature_locks(const std::vector<vec3>& p_positions, const std::vector<uint32_t>& p_indices)
{
    const size_t count = p_positions.size();
    std::vector<uint32_t> canon(count);
    meshopt_generatePositionRemap(canon.data(), &p_positions[0].x, count, sizeof(vec3));
    struct Edge {
        uint64_t key;
        vec3 normal;
    };
    std::vector<Edge> edges;
    edges.reserve(p_indices.size());
    for (size_t t = 0; t + 2 < p_indices.size(); t += 3) {
        const uint32_t v[3] = { canon[p_indices[t]], canon[p_indices[t + 1]], canon[p_indices[t + 2]] };
        if (v[0] == v[1] || v[1] == v[2] || v[0] == v[2]) continue;
        const vec3 fn = cross(p_positions[v[1]] - p_positions[v[0]], p_positions[v[2]] - p_positions[v[0]]);
        const float len = glm::length(fn);
        if (len <= 0.0f) continue;
        for (uint32_t k = 0; k < 3; k++) {
            const uint32_t a = std::min(v[k], v[(k + 1) % 3]);
            const uint32_t b = std::max(v[k], v[(k + 1) % 3]);
            edges.push_back({ ((uint64_t)a << 32) | b, fn / len });
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& p_a, const Edge& p_b) { return p_a.key < p_b.key; });
    std::vector<uint8_t> locked_canon(count, 0);
    const float crease = std::cos(glm::radians(ProxyCooker::CREASE_DEGREES));
    for (size_t i = 0; i < edges.size();) {
        size_t j = i + 1;
        while (j < edges.size() && edges[j].key == edges[i].key) j++;
        bool feature = j - i == 1;
        for (size_t a = i; a < j && !feature; a++) {
            for (size_t b = a + 1; b < j; b++) {
                if (dot(edges[a].normal, edges[b].normal) < crease) {
                    feature = true;
                    break;
                }
            }
        }
        if (feature) {
            locked_canon[(uint32_t)(edges[i].key >> 32)] = 1;
            locked_canon[(uint32_t)(edges[i].key & 0xFFFFFFFFu)] = 1;
        }
        i = j;
    }
    std::vector<uint8_t> locks(count, 0);
    for (size_t v = 0; v < count; v++) {
        if (locked_canon[canon[v]]) locks[v] = meshopt_SimplifyVertex_Lock;
    }
    return locks;
}

static float _surface_area(const std::vector<vec3>& p_positions, const std::vector<uint32_t>& p_indices)
{
    double area = 0.0;
    for (size_t t = 0; t + 2 < p_indices.size(); t += 3) {
        const vec3& a = p_positions[p_indices[t]];
        area += 0.5 * (double)glm::length(cross(p_positions[p_indices[t + 1]] - a, p_positions[p_indices[t + 2]] - a));
    }
    return (float)area;
}

struct ProxySimplified {
    std::vector<ProxyWeldKey> welded;
    std::vector<vec3> positions;
    std::vector<vec3> normals;
    std::vector<uint32_t> indices;
    std::vector<uint8_t> locks;
    float error = 0.0f;
    bool sloppy = false;
};

static bool _simplify(const ProxyCooker::Source& src, bool p_rough, ProxySimplified& r_out)
{
    r_out = {};
    const size_t index_count = src.indices.size() - src.indices.size() % 3;
    if (index_count == 0 || src.positions.empty()) return false;

    const size_t vertex_count = src.positions.size();
    std::vector<ProxyWeldKey> keys(vertex_count);
    const bool skinned = src.skin.size() == vertex_count;
    for (size_t v = 0; v < vertex_count; v++) {
        const SkinVertex sv = skinned ? src.skin[v] : SkinVertex{ u8vec4(0), u8vec4(0) };
        keys[v] = { src.positions[v], src.normals[v], std::min<uint32_t>(src.vertex_slots[v], LMESH_PROXY_MAX_SLOTS), sv.joints, sv.weights };
    }

    std::vector<uint32_t> remap(vertex_count);
    const size_t welded_count = meshopt_generateVertexRemap(remap.data(), src.indices.data(), index_count, keys.data(), vertex_count, sizeof(ProxyWeldKey));
    std::vector<ProxyWeldKey>& welded = r_out.welded;
    welded.resize(welded_count);
    meshopt_remapVertexBuffer(welded.data(), keys.data(), vertex_count, sizeof(ProxyWeldKey), remap.data());
    std::vector<uint32_t> indices(index_count);
    meshopt_remapIndexBuffer(indices.data(), src.indices.data(), index_count, remap.data());

    std::vector<vec3>& positions = r_out.positions;
    std::vector<vec3>& normals = r_out.normals;
    positions.resize(welded_count);
    normals.resize(welded_count);
    for (size_t v = 0; v < welded_count; v++) {
        positions[v] = welded[v].position;
        normals[v] = _oct_decode(welded[v].normal);
    }

    const float normal_weight = p_rough ? 0.0f : ProxyCooker::NORMAL_WEIGHT;
    const float weights[3] = { normal_weight, normal_weight, normal_weight };
    const float area = _surface_area(positions, indices);
    const float error_limit = p_rough ? std::max(std::max(src.radius, 1e-4f) * ProxyCooker::ERROR_RELATIVE, ProxyCooker::ROUGH_ERROR) : std::max(src.radius, 1e-4f) * ProxyCooker::ERROR_RELATIVE;
    const uint32_t target = p_rough ? (uint32_t)std::clamp(area * ProxyCooker::ROUGH_TRIS_PER_SQUARE_METER, (float)ProxyCooker::MIN_TRIS, (float)ProxyCooker::MAX_TRIS) : ProxyCooker::budget(area);
    const uint32_t hard = target * ProxyCooker::HARD_CAP_SCALE;
    r_out.locks = p_rough ? std::vector<uint8_t>(welded_count, 0) : _feature_locks(positions, indices);
    const std::vector<uint8_t>& locks = r_out.locks;
    std::vector<uint32_t>& simplified = r_out.indices;
    simplified.resize(index_count);
    float error = 0.0f;
    const unsigned int flags = meshopt_SimplifyErrorAbsolute | meshopt_SimplifyLockBorder | meshopt_SimplifyPrune;
    size_t n = meshopt_simplifyWithAttributes(simplified.data(), indices.data(), index_count, &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, locks.data(), (size_t)ProxyCooker::MIN_TRIS * 3, error_limit, flags, &error);
    if (n / 3 > target) n = meshopt_simplifyWithAttributes(simplified.data(), indices.data(), index_count, &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, locks.data(), (size_t)target * 3, error_limit * ProxyCooker::CAP_ERROR_SCALE, flags, &error);
    std::vector<uint8_t> seen;
    auto too_big = [&](size_t p_n) {
        if (p_n / 3 > hard) return true;
        seen.assign(welded_count, 0);
        uint32_t verts = 0;
        for (size_t i = 0; i < p_n; i++) {
            if (!seen[simplified[i]]) { seen[simplified[i]] = 1; verts++; }
        }
        return verts > LMESH_PROXY_MAX_VERTS;
    };
    for (const uint8_t* lock : { locks.data(), (const uint8_t*)nullptr }) {
        for (float scale = ProxyCooker::PRUNE_ERROR_START; too_big(n) && scale <= ProxyCooker::PRUNE_ERROR_MAX; scale *= ProxyCooker::PRUNE_ERROR_GROWTH) {
            n = meshopt_simplifyWithAttributes(simplified.data(), indices.data(), index_count, &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, lock, (size_t)hard * 3, std::max(src.radius, 1e-4f) * scale, meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPrune, &error);
        }
    }
    if (too_big(n) || (n < 3 && index_count / 3 > hard)) {
        n = meshopt_simplifySloppy(simplified.data(), indices.data(), index_count, &positions[0].x, welded_count, sizeof(vec3), nullptr, (size_t)target * 3, FLT_MAX, &error);
        error *= std::max(src.radius, 1e-4f);
        r_out.sloppy = true;
    }
    if (n < 3) {
        if (index_count / 3 > hard) return false;
        simplified = indices;
        n = index_count;
        error = 0.0f;
    }
    simplified.resize(n);
    r_out.error = error;
    return true;
}

std::vector<uint32_t> ProxyCooker::cook(const Source& p_src, const ImportStep* p_step, Stats& r_stats)
{
    r_stats = {};
    const bool skinned_input = !p_src.skin.empty() && p_src.skin.size() == p_src.positions.size();
    if (!skinned_input && p_src.radius < ROUGH_MIN_RADIUS) return {};
    std::vector<uint32_t> sdf_words;
    SdfCooker::Field field;
    if (!skinned_input) {
        const ImportStep sdf_step = p_step ? p_step->sub(0.0f, SHARE_SDF) : ImportStep{};
        SdfCooker::Stats sdf_stats;
        sdf_words = SdfCooker::bake(p_src.positions, p_src.vertex_slots, p_src.indices, p_step ? &sdf_step : nullptr, sdf_stats, &field);
        if (p_step && p_step->cancelled()) return {};
        if (!sdf_words.empty()) {
            r_stats.sdf_voxel = sdf_stats.voxel;
            r_stats.sdf_dims = sdf_stats.dims;
            r_stats.sdf_words = sdf_stats.words;
        }
    }
    const float share_base = skinned_input ? 0.0f : SHARE_SDF;
    auto report = [&](float p_t) { if (p_step) p_step->report(share_base + (1.0f - share_base) * p_t); };

    ProxySimplified simple;
    const Source* chosen = &p_src;
    Source remeshed;
    bool closed = false;
    if (!skinned_input && !field.dist.empty()) {
        _close_field(field, ROUGH_CLOSE_RADIUS);
        if (_remesh(field, field.voxel, p_src.radius, remeshed) && _simplify(remeshed, true, simple)) {
            chosen = &remeshed;
            closed = true;
            r_stats.remesh_tris = (uint32_t)(remeshed.indices.size() / 3);
        }
    }
    if (!closed && !_simplify(p_src, false, simple)) return {};
    const Source& src = *chosen;
    r_stats.source_tris = (uint32_t)((src.indices.size() - src.indices.size() % 3) / 3);
    const bool skinned = src.skin.size() == src.positions.size();
    std::vector<ProxyWeldKey>& welded = simple.welded;
    std::vector<vec3>& positions = simple.positions;
    std::vector<vec3>& normals = simple.normals;
    std::vector<uint32_t>& simplified = simple.indices;
    const size_t welded_count = welded.size();
    const float normal_weight = closed ? 0.0f : NORMAL_WEIGHT;
    const float weights[3] = { normal_weight, normal_weight, normal_weight };
    const unsigned int flags = meshopt_SimplifyErrorAbsolute | meshopt_SimplifyLockBorder | meshopt_SimplifyPrune;
    float error = simple.error;
    if (simplified.size() < 3) return {};
    report(SHARE_SIMPLIFY);

    if (src.radius <= INTERIOR_MAX_RADIUS) {
        const uint32_t count = (uint32_t)(simplified.size() / 3);
        std::vector<ProxyBuildTri> probe(count);
        std::vector<vec3> corners((size_t)count * 3);
        for (uint32_t t = 0; t < count; t++) {
            for (uint32_t k = 0; k < 3; k++) corners[t * 3 + k] = positions[simplified[t * 3 + k]];
            probe[t].min = glm::min(corners[t * 3], glm::min(corners[t * 3 + 1], corners[t * 3 + 2]));
            probe[t].max = glm::max(corners[t * 3], glm::max(corners[t * 3 + 1], corners[t * 3 + 2]));
            probe[t].center = (probe[t].min + probe[t].max) * 0.5f;
        }
        const std::vector<bool> visible = _visible_tris(probe, corners, src.radius);
        std::vector<uint32_t> kept;
        kept.reserve(simplified.size());
        for (uint32_t t = 0; t < count; t++) {
            if (visible[t]) kept.insert(kept.end(), simplified.begin() + t * 3, simplified.begin() + t * 3 + 3);
        }
        if (kept.size() >= 3) {
            r_stats.interior = count - (uint32_t)(kept.size() / 3);
            simplified = std::move(kept);
        }
    }

    std::vector<uint32_t> words = _build_level(welded, positions, simplified, skinned, r_stats);
    if (words.empty()) return {};
    const uint32_t flags_word = offsetof(LMeshProxyHeader, flags) / sizeof(uint32_t);
    words[flags_word] = closed ? LMESH_PROXY_FLAG_CLOSED : 0u;
    report(SHARE_BUILD);

    const uint32_t high_tris = (uint32_t)(simplified.size() / 3);
    if (high_tris >= LOD_MIN_TRIS) {
        const uint32_t lod_target = std::max(MIN_TRIS, high_tris / LOD_RATIO);
        const float lod_error = closed ? std::max(std::max(src.radius, 1e-4f) * LOD_ERROR_RELATIVE, ROUGH_LOD_ERROR) : std::max(src.radius, 1e-4f) * LOD_ERROR_RELATIVE;
        std::vector<uint32_t> low(simplified.size());
        float low_error = 0.0f;
        size_t ln = meshopt_simplifyWithAttributes(low.data(), simplified.data(), simplified.size(), &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, simple.locks.data(), (size_t)lod_target * 3, lod_error, flags | meshopt_SimplifySparse, &low_error);
        if (ln / 3 > lod_target * 2) ln = meshopt_simplifyWithAttributes(low.data(), simplified.data(), simplified.size(), &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, nullptr, (size_t)lod_target * 3, lod_error, flags | meshopt_SimplifySparse, &low_error);
        if (ln / 3 > lod_target * 2) ln = meshopt_simplifyWithAttributes(low.data(), simplified.data(), simplified.size(), &positions[0].x, welded_count, sizeof(vec3), &normals[0].x, sizeof(vec3), weights, 3, nullptr, (size_t)lod_target * 3, lod_error, meshopt_SimplifyErrorAbsolute | meshopt_SimplifySparse, &low_error);
        low.resize(ln);
        if (ln >= 3 && ln / 3 <= high_tris * 3 / 4) {
            Stats low_stats;
            std::vector<uint32_t> low_words = _build_level(welded, positions, low, skinned, low_stats);
            if (!low_words.empty()) low_words[flags_word] = closed ? LMESH_PROXY_FLAG_CLOSED : 0u;
            if (!low_words.empty()) {
                const uint32_t lod_offset = (uint32_t)words.size();
                words[offsetof(LMeshProxyHeader, lod_offset) / sizeof(uint32_t)] = lod_offset;
                words.insert(words.end(), low_words.begin(), low_words.end());
                r_stats.lod_tris = low_stats.tris;
            }
        }
    }
    if (!sdf_words.empty()) {
        words[offsetof(LMeshProxyHeader, sdf_offset) / sizeof(uint32_t)] = (uint32_t)words.size();
        words.insert(words.end(), sdf_words.begin(), sdf_words.end());
    }
    report(1.0f);
    r_stats.error = error;
    return words;
}

}
