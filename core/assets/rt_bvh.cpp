#include <core/assets/rt_bvh.h>
#include <algorithm>
#include <cfloat>
#include <deque>
#include <numeric>
#include <cmath>

namespace lumen {

static constexpr uint32_t BINS = 16;
static constexpr float TRAVERSE_COST = 1.0f;
static constexpr float INTERSECT_COST = 1.0f;
static constexpr uint32_t MEDIAN_DEPTH = 20;
static constexpr int EXPONENT_MIN = -126;
static constexpr int EXPONENT_MAX = 127;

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
    uint32_t left = RT_BVH_NONE;
    uint32_t right = RT_BVH_NONE;
};

struct Builder
{
    const std::vector<vec3>& lo;
    const std::vector<vec3>& hi;
    std::vector<vec3> centers;
    std::vector<uint32_t>& order;
    uint32_t leaf;
    uint32_t max_leaf;
    std::vector<BuildNode> nodes;

    Box range_box(uint32_t p_first, uint32_t p_count) const {
        Box b;
        for (uint32_t i = p_first; i < p_first + p_count; i++) {
            b.lo = glm::min(b.lo, lo[order[i]]);
            b.hi = glm::max(b.hi, hi[order[i]]);
        }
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

        Box bins[BINS];
        uint32_t counts[BINS] = {};
        const float scale = (float)BINS / ext[axis];
        auto bin_of = [&](uint32_t t) { return std::min(BINS - 1, (uint32_t)((centers[t][axis] - cb.lo[axis]) * scale)); };
        for (uint32_t i = p_first; i < p_first + p_count; i++) {
            const uint32_t b = bin_of(order[i]);
            counts[b]++;
            bins[b].lo = glm::min(bins[b].lo, lo[order[i]]);
            bins[b].hi = glm::max(bins[b].hi, hi[order[i]]);
        }

        float right_area[BINS] = {};
        uint32_t right_count[BINS] = {};
        Box acc;
        uint32_t n = 0;
        for (uint32_t i = BINS - 1; i > 0; i--) {
            acc.grow(bins[i]);
            n += counts[i];
            right_area[i] = acc.area();
            right_count[i] = n;
        }

        float best_cost = FLT_MAX;
        uint32_t best = 0;
        acc = Box{};
        n = 0;
        for (uint32_t i = 0; i + 1 < BINS; i++) {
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
        const float split_cost = TRAVERSE_COST + INTERSECT_COST * best_cost / std::max(p_box.area(), 1e-12f);
        if (split_cost >= INTERSECT_COST * (float)p_count && p_count <= max_leaf) return false;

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
        if (p_count > leaf && split(p_first, p_count, node.box, p_depth >= MEDIAN_DEPTH, mid)) {
            node.left = build(p_first, mid - p_first, p_depth + 1);
            node.right = build(mid, p_first + p_count - mid, p_depth + 1);
            node.count = 0;
        }
        nodes[index] = node;
        return index;
    }
};

}

void rt_bvh_pack(RtBvhNode& r_node, const vec3* p_lo, const vec3* p_hi, const uint32_t* p_child, const uint32_t* p_count, uint32_t p_n)
{
    r_node = {};
    vec3 lo(FLT_MAX), hi(-FLT_MAX);
    for (uint32_t s = 0; s < p_n; s++) {
        lo = glm::min(lo, p_lo[s]);
        hi = glm::max(hi, p_hi[s]);
    }
    if (p_n == 0) lo = hi = vec3(0.0f);
    r_node.origin = lo;
    vec3 scale;
    for (int a = 0; a < 3; a++) {
        const float extent = hi[a] - lo[a];
        int e = extent > 0.0f ? (int)std::ceil(std::log2(extent / 255.0f)) : EXPONENT_MIN;
        e = std::clamp(e, EXPONENT_MIN, EXPONENT_MAX);
        while (e < EXPONENT_MAX && std::ldexp(255.0f, e) < extent) e++;
        scale[a] = std::ldexp(1.0f, e);
        r_node.exponents |= ((uint32_t)(int8_t)e & 0xFFu) << (8 * a);
    }
    for (uint32_t s = 0; s < RT_BVH_WIDTH; s++) {
        if (s >= p_n) {
            r_node.child[s] = RT_BVH_NONE;
            continue;
        }
        r_node.child[s] = p_child[s];
        r_node.counts |= (std::min(p_count[s], 255u) & 0xFFu) << (8 * s);
        for (int a = 0; a < 3; a++) {
            int ql = (int)std::floor((p_lo[s][a] - lo[a]) / scale[a]);
            int qh = (int)std::ceil((p_hi[s][a] - lo[a]) / scale[a]);
            ql = std::clamp(ql, 0, 255);
            qh = std::clamp(qh, 0, 255);
            while (ql > 0 && lo[a] + (float)ql * scale[a] > p_lo[s][a]) ql--;
            while (qh < 255 && lo[a] + (float)qh * scale[a] < p_hi[s][a]) qh++;
            r_node.lo[a] |= (uint32_t)ql << (8 * s);
            r_node.hi[a] |= (uint32_t)qh << (8 * s);
        }
    }
}

void rt_bvh_child_box(const RtBvhNode& p_node, uint32_t p_slot, vec3& r_lo, vec3& r_hi)
{
    for (int a = 0; a < 3; a++) {
        const float scale = std::ldexp(1.0f, (int)(int8_t)((p_node.exponents >> (8 * a)) & 0xFFu));
        r_lo[a] = p_node.origin[a] + (float)((p_node.lo[a] >> (8 * p_slot)) & 0xFFu) * scale;
        r_hi[a] = p_node.origin[a] + (float)((p_node.hi[a] >> (8 * p_slot)) & 0xFFu) * scale;
    }
}

void rt_bvh_node_box(const RtBvhNode& p_node, vec3& r_lo, vec3& r_hi)
{
    r_lo = vec3(FLT_MAX);
    r_hi = vec3(-FLT_MAX);
    for (uint32_t s = 0; s < RT_BVH_WIDTH; s++) {
        if (p_node.child[s] == RT_BVH_NONE) continue;
        vec3 l, h;
        rt_bvh_child_box(p_node, s, l, h);
        r_lo = glm::min(r_lo, l);
        r_hi = glm::max(r_hi, h);
    }
}

uint32_t rt_bvh_count(const RtBvhNode& p_node, uint32_t p_slot)
{
    return (p_node.counts >> (8 * p_slot)) & 0xFFu;
}

const char* rt_bvh_build(const std::vector<vec3>& p_lo, const std::vector<vec3>& p_hi, uint32_t p_leaf, uint32_t p_max_leaf, uint32_t p_item_base, uint32_t p_node_base, RtBvhResult& r_out)
{
    r_out.order.clear();
    r_out.nodes.clear();
    r_out.levels.clear();
    r_out.root = RT_BVH_NONE;
    const uint32_t count = (uint32_t)p_lo.size();
    if (count == 0) return nullptr;

    r_out.order.resize(count);
    std::iota(r_out.order.begin(), r_out.order.end(), 0u);
    Builder b{ p_lo, p_hi, {}, r_out.order, std::max(p_leaf, 1u), std::max(p_max_leaf, p_leaf), {} };
    b.centers.resize(count);
    for (uint32_t i = 0; i < count; i++) b.centers[i] = (p_lo[i] + p_hi[i]) * 0.5f;
    b.nodes.reserve((size_t)count * 2);
    b.build(0, count, 0);
    const std::vector<BuildNode>& bn = b.nodes;

    if (bn[0].count) {
        RtBvhNode root{};
        const uint32_t child = p_item_base + bn[0].first;
        rt_bvh_pack(root, &bn[0].box.lo, &bn[0].box.hi, &child, &bn[0].count, 1);
        r_out.nodes.push_back(root);
        r_out.levels = { 0u, 1u };
        r_out.root = p_node_base;
        return nullptr;
    }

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
            if (depth >= RT_BVH_MAX_LEVELS) return "BVH is too deep";
            r_out.levels.push_back((uint32_t)r_out.nodes.size());
        }
        uint32_t list[RT_BVH_WIDTH] = { bn[item.build].left, bn[item.build].right };
        uint32_t n = 2;
        while (n < RT_BVH_WIDTH) {
            int pick = -1;
            float best = -1.0f;
            for (uint32_t i = 0; i < n; i++) {
                if (bn[list[i]].count) continue;
                const float a = bn[list[i]].box.area();
                if (a > best) {
                    best = a;
                    pick = (int)i;
                }
            }
            if (pick < 0) break;
            const BuildNode& c = bn[list[pick]];
            list[pick] = c.left;
            list[n++] = c.right;
        }
        vec3 lo[RT_BVH_WIDTH], hi[RT_BVH_WIDTH];
        uint32_t child[RT_BVH_WIDTH], cnt[RT_BVH_WIDTH];
        for (uint32_t s = 0; s < n; s++) {
            const BuildNode& c = bn[list[s]];
            lo[s] = c.box.lo;
            hi[s] = c.box.hi;
            if (c.count) {
                child[s] = p_item_base + c.first;
                cnt[s] = c.count;
            } else {
                child[s] = p_node_base + next++;
                cnt[s] = 0;
                queue.push_back({ list[s], item.depth + 1 });
            }
        }
        RtBvhNode node;
        rt_bvh_pack(node, lo, hi, child, cnt, n);
        r_out.nodes.push_back(node);
    }
    r_out.levels.push_back((uint32_t)r_out.nodes.size());
    r_out.root = p_node_base;
    return nullptr;
}

}
