#include <core/assets/lmesh.h>
#include <algorithm>
#include <cfloat>
#include <cstring>
#include <deque>

namespace lumen {

static constexpr uint32_t RT_BINS = 16;
static constexpr uint32_t RT_MAX_LEAF = 16;
static constexpr float RT_TRAVERSE_COST = 1.0f;
static constexpr float RT_INTERSECT_COST = 1.0f;
static constexpr uint32_t RT_MEDIAN_DEPTH = 36;

namespace {

struct Box
{
    vec3 lo = vec3(FLT_MAX);
    vec3 hi = vec3(-FLT_MAX);

    void grow(const vec3& p) { lo = glm::min(lo, p); hi = glm::max(hi, p); }
    void grow(const Box& b) { lo = glm::min(lo, b.lo); hi = glm::max(hi, b.hi); }
    bool valid() const { return lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z; }
    float area() const {
        if (!valid()) return 0.0f;
        const vec3 e = hi - lo;
        return 2.0f * (e.x * e.y + e.y * e.z + e.z * e.x);
    }
};

struct BuildNode
{
    Box box;
    uint32_t first = 0;
    uint32_t count = 0;
    uint32_t left = LMESH_RT_NONE;
    uint32_t right = LMESH_RT_NONE;
};

struct Builder
{
    const std::vector<Box>& tri_boxes;
    const std::vector<vec3>& centers;
    std::vector<uint32_t>& order;
    std::vector<BuildNode> nodes;

    Box range_box(uint32_t p_first, uint32_t p_count) const {
        Box b;
        for (uint32_t i = p_first; i < p_first + p_count; i++) b.grow(tri_boxes[order[i]]);
        return b;
    }

    bool split(uint32_t p_first, uint32_t p_count, const Box& p_box, bool p_force_median, uint32_t& r_mid) {
        Box cb;
        for (uint32_t i = p_first; i < p_first + p_count; i++) cb.grow(centers[order[i]]);
        const vec3 ext = cb.hi - cb.lo;
        const int axis = ext.x >= ext.y && ext.x >= ext.z ? 0 : (ext.y >= ext.z ? 1 : 2);
        auto first = order.begin() + p_first;
        auto last = first + p_count;
        auto median = [&]() {
            std::nth_element(first, first + p_count / 2, last, [&](uint32_t a, uint32_t b) { return centers[a][axis] < centers[b][axis]; });
            r_mid = p_first + p_count / 2;
            return true;
        };

        if (ext[axis] <= 0.0f || p_force_median) return median();

        Box bins[RT_BINS];
        uint32_t counts[RT_BINS] = {};
        const float scale = (float)RT_BINS / ext[axis];
        auto bin_of = [&](uint32_t t) { return std::min(RT_BINS - 1, (uint32_t)((centers[t][axis] - cb.lo[axis]) * scale)); };
        for (uint32_t i = p_first; i < p_first + p_count; i++) {
            const uint32_t b = bin_of(order[i]);
            counts[b]++;
            bins[b].grow(tri_boxes[order[i]]);
        }

        float right_area[RT_BINS] = {};
        uint32_t right_count[RT_BINS] = {};
        Box acc;
        uint32_t n = 0;
        for (uint32_t i = RT_BINS - 1; i > 0; i--) {
            acc.grow(bins[i]);
            n += counts[i];
            right_area[i] = acc.area();
            right_count[i] = n;
        }

        float best_cost = FLT_MAX;
        uint32_t best = 0;
        acc = Box{};
        n = 0;
        for (uint32_t i = 0; i + 1 < RT_BINS; i++) {
            acc.grow(bins[i]);
            n += counts[i];
            if (n == 0 || right_count[i + 1] == 0) continue;
            const float cost = acc.area() * (float)n + right_area[i + 1] * (float)right_count[i + 1];
            if (cost < best_cost) {
                best_cost = cost;
                best = i;
            }
        }

        if (best_cost == FLT_MAX) return median();
        const float parent_area = std::max(p_box.area(), 1e-12f);
        const float split_cost = RT_TRAVERSE_COST + RT_INTERSECT_COST * best_cost / parent_area;
        const float leaf_cost = RT_INTERSECT_COST * (float)p_count;
        if (split_cost >= leaf_cost && p_count <= RT_MAX_LEAF) return false;

        auto mid = std::partition(first, last, [&](uint32_t t) { return bin_of(t) <= best; });
        r_mid = (uint32_t)(mid - order.begin());
        if (r_mid == p_first || r_mid == p_first + p_count) return median();
        return true;
    }

    uint32_t build(uint32_t p_first, uint32_t p_count, uint32_t p_depth) {
        const uint32_t index = (uint32_t)nodes.size();
        nodes.push_back({});
        BuildNode node;
        node.box = range_box(p_first, p_count);
        node.first = p_first;
        node.count = p_count;
        uint32_t mid = 0;
        if (p_count > LMESH_RT_LEAF_TRIS && split(p_first, p_count, node.box, p_depth >= RT_MEDIAN_DEPTH, mid)) {
            node.left = build(p_first, mid - p_first, p_depth + 1);
            node.right = build(mid, p_first + p_count - mid, p_depth + 1);
            node.count = 0;
        }
        nodes[index] = node;
        return index;
    }
};

}

size_t lmesh_rt_bytes(const LMeshRtHeader& p_header, bool p_skinned)
{
    size_t bytes = sizeof(LMeshRtHeader);
    bytes += (size_t)p_header.vertex_count * (sizeof(vec3) + sizeof(VertexAttributes) + (p_skinned ? sizeof(SkinVertex) : 0));
    bytes += (size_t)p_header.tri_count * 4 * sizeof(uint32_t);
    bytes += (size_t)p_header.node_count * sizeof(LMeshRtNode);
    bytes += ((size_t)p_header.level_count + 1) * sizeof(uint32_t);
    return bytes;
}

const char* lmesh_rt_build(const LMeshSource& p_src, uint32_t p_lod, LMeshRtData& r_rt)
{
    r_rt = {};
    const uint32_t vertex_count = (uint32_t)p_src.positions.size();
    const bool skinned = !p_src.skin.empty();
    auto level_of = [&](uint32_t p_group) { return p_group == CLUSTER_GROUP_NONE ? 0u : p_src.groups[p_group].level; };

    std::vector<uint32_t> tris;
    if (p_src.clusters.empty()) {
        for (uint32_t t = 0; t < (uint32_t)p_src.indices.size() / 3; t++) tris.push_back(t);
    } else {
        for (const Cluster& c : p_src.clusters) {
            if (c.self_group != CLUSTER_GROUP_NONE && c.self_group >= p_src.groups.size()) return "cluster self_group out of range";
            if (c.parent_group != CLUSTER_GROUP_NONE && c.parent_group >= p_src.groups.size()) return "cluster parent_group out of range";
            if (level_of(c.self_group) > p_lod) continue;
            if (c.parent_group != CLUSTER_GROUP_NONE && level_of(c.parent_group) <= p_lod) continue;
            for (uint32_t i = 0; i < c.index_count; i += 3) tris.push_back((c.index_base + i) / 3);
        }
    }
    if (tris.empty()) return "ray tracing LOD has no triangles";

    std::vector<uint32_t> remap(vertex_count, LMESH_RT_NONE);
    std::vector<uint32_t> used;
    auto vertex = [&](uint32_t p_v) {
        if (remap[p_v] == LMESH_RT_NONE) {
            remap[p_v] = (uint32_t)used.size();
            used.push_back(p_v);
        }
        return remap[p_v];
    };

    const uint32_t tri_count = (uint32_t)tris.size();
    std::vector<uint32_t> src_indices(tri_count * 3);
    std::vector<uint32_t> src_slots(tri_count);
    for (uint32_t t = 0; t < tri_count; t++) {
        for (uint32_t k = 0; k < 3; k++) src_indices[t * 3 + k] = vertex(p_src.indices[tris[t] * 3 + k]);
        src_slots[t] = tris[t] < p_src.tri_slots.size() ? p_src.tri_slots[tris[t]] : 0u;
    }

    r_rt.positions.resize(used.size());
    r_rt.attributes.resize(used.size());
    if (skinned) r_rt.skin.resize(used.size());
    for (uint32_t i = 0; i < (uint32_t)used.size(); i++) {
        const uint32_t v = used[i];
        r_rt.positions[i] = p_src.pos_min + vec3(p_src.positions[v].position) / 65535.0f * p_src.pos_extent;
        r_rt.attributes[i] = p_src.attributes[v];
        if (skinned) r_rt.skin[i] = p_src.skin[v];
    }

    std::vector<Box> tri_boxes(tri_count);
    std::vector<vec3> centers(tri_count);
    for (uint32_t t = 0; t < tri_count; t++) {
        Box b;
        for (uint32_t k = 0; k < 3; k++) b.grow(r_rt.positions[src_indices[t * 3 + k]]);
        tri_boxes[t] = b;
        centers[t] = (b.lo + b.hi) * 0.5f;
    }

    std::vector<uint32_t> order(tri_count);
    for (uint32_t t = 0; t < tri_count; t++) order[t] = t;
    Builder builder{ tri_boxes, centers, order, {} };
    builder.nodes.reserve(tri_count * 2);
    builder.build(0, tri_count, 0);

    r_rt.indices.resize(tri_count * 3);
    r_rt.slots.resize(tri_count);
    for (uint32_t i = 0; i < tri_count; i++) {
        const uint32_t t = order[i];
        for (uint32_t k = 0; k < 3; k++) r_rt.indices[i * 3 + k] = src_indices[t * 3 + k];
        r_rt.slots[i] = src_slots[t];
    }

    const std::vector<BuildNode>& bn = builder.nodes;
    auto fill = [&](LMeshRtNode& r_node, uint32_t p_side, uint32_t p_build, uint32_t p_target) {
        const BuildNode& c = bn[p_build];
        r_node.lo[p_side] = c.box.lo;
        r_node.hi[p_side] = c.box.hi;
        r_node.child[p_side] = c.count ? c.first : p_target;
        r_node.count[p_side] = c.count;
    };

    if (bn[0].count) {
        LMeshRtNode root{};
        fill(root, 0, 0, 0);
        root.lo[1] = root.hi[1] = vec3(0.0f);
        root.child[1] = LMESH_RT_NONE;
        root.count[1] = 0;
        r_rt.nodes.push_back(root);
        r_rt.levels = { 0u, 1u };
    } else {
        struct Item { uint32_t build; uint32_t depth; };
        std::deque<Item> queue;
        queue.push_back({ 0u, 0u });
        uint32_t next = 1;
        uint32_t depth = UINT32_MAX;
        while (!queue.empty()) {
            const Item item = queue.front();
            queue.pop_front();
            if (item.depth != depth) {
                depth = item.depth;
                if (depth >= LMESH_RT_MAX_LEVELS) return "ray tracing BVH is too deep";
                r_rt.levels.push_back((uint32_t)r_rt.nodes.size());
            }
            const BuildNode& b = bn[item.build];
            LMeshRtNode node{};
            const uint32_t kids[2] = { b.left, b.right };
            for (uint32_t s = 0; s < 2; s++) {
                uint32_t target = 0;
                if (bn[kids[s]].count == 0) {
                    target = next++;
                    queue.push_back({ kids[s], item.depth + 1 });
                }
                fill(node, s, kids[s], target);
            }
            r_rt.nodes.push_back(node);
        }
        r_rt.levels.push_back((uint32_t)r_rt.nodes.size());
    }

    r_rt.header.lod = p_lod;
    r_rt.header.vertex_count = (uint32_t)r_rt.positions.size();
    r_rt.header.tri_count = tri_count;
    r_rt.header.node_count = (uint32_t)r_rt.nodes.size();
    r_rt.header.level_count = (uint32_t)r_rt.levels.size() - 1;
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
    _put(r_out, p_rt.positions.data(), p_rt.positions.size());
    _put(r_out, p_rt.attributes.data(), p_rt.attributes.size());
    _put(r_out, p_rt.indices.data(), p_rt.indices.size());
    _put(r_out, p_rt.slots.data(), p_rt.slots.size());
    if (p_skinned) _put(r_out, p_rt.skin.data(), p_rt.skin.size());
    _put(r_out, p_rt.nodes.data(), p_rt.nodes.size());
    _put(r_out, p_rt.levels.data(), p_rt.levels.size());
}

const char* lmesh_rt_parse(const uint8_t* p_data, size_t p_size, bool p_skinned, LMeshRtData& r_rt)
{
    r_rt = {};
    if (p_size == 0) return nullptr;
    if (p_size < sizeof(LMeshRtHeader)) return "truncated ray tracing section";
    LMeshRtHeader h;
    std::memcpy(&h, p_data, sizeof(h));
    if (h.vertex_count > (1u << 26) || h.tri_count > (1u << 26) || h.node_count > (1u << 27) || h.level_count == 0 || h.level_count > LMESH_RT_MAX_LEVELS) return "ray tracing counts out of range";
    if (lmesh_rt_bytes(h, p_skinned) != p_size) return "ray tracing section size mismatch";
    size_t at = sizeof(LMeshRtHeader);
    bool ok = _take(p_data, p_size, at, r_rt.positions, h.vertex_count)
        && _take(p_data, p_size, at, r_rt.attributes, h.vertex_count)
        && _take(p_data, p_size, at, r_rt.indices, (size_t)h.tri_count * 3)
        && _take(p_data, p_size, at, r_rt.slots, h.tri_count);
    if (ok && p_skinned) ok = _take(p_data, p_size, at, r_rt.skin, h.vertex_count);
    ok = ok && _take(p_data, p_size, at, r_rt.nodes, h.node_count) && _take(p_data, p_size, at, r_rt.levels, (size_t)h.level_count + 1);
    if (!ok) {
        r_rt = {};
        return "truncated ray tracing section";
    }
    for (uint32_t v : r_rt.indices) {
        if (v >= h.vertex_count) {
            r_rt = {};
            return "ray tracing index out of range";
        }
    }
    for (const LMeshRtNode& n : r_rt.nodes) {
        for (uint32_t s = 0; s < 2; s++) {
            if (n.child[s] == LMESH_RT_NONE) continue;
            const bool bad = n.count[s] ? (uint64_t)n.child[s] + n.count[s] > h.tri_count : n.child[s] >= h.node_count;
            if (bad) {
                r_rt = {};
                return "ray tracing node out of range";
            }
        }
    }
    if (r_rt.levels.back() != h.node_count) {
        r_rt = {};
        return "ray tracing levels disagree with the node count";
    }
    r_rt.header = h;
    return nullptr;
}

}
