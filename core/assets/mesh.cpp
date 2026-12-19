#include <core/assets/mesh.h>
#include <core/assets/asset_common.h>
#include <core/base/error.h>
#include <core/io/file_io.h>
#include <meshoptimizer.h>
#include <toml++/toml.hpp>
#include <algorithm>
#include <cstddef>
#include <cfloat>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_map>
#include <vector>
#include <core/base/hash.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/constants.hpp>

namespace hh {

static uint32_t _expand_bits10(uint32_t p_v)
{
    p_v &= 1023u;
    p_v = (p_v | (p_v << 16)) & 0x030000FFu;
    p_v = (p_v | (p_v << 8)) & 0x0300F00Fu;
    p_v = (p_v | (p_v << 4)) & 0x030C30C3u;
    p_v = (p_v | (p_v << 2)) & 0x09249249u;
    return p_v;
}

static uint32_t _morton(vec3 p_point, vec3 p_min, vec3 p_extent)
{
    const vec3 n = clamp((p_point - p_min) / glm::max(p_extent, vec3(1e-6f)), 0.0f, 1.0f) * 1023.0f;
    return _expand_bits10((uint32_t)n.x) | (_expand_bits10((uint32_t)n.y) << 1) | (_expand_bits10((uint32_t)n.z) << 2);
}

static constexpr uint32_t OBB_SPIN_STEPS = 8;
static constexpr uint32_t OBB_EXTENT_MARGIN = 2;

static mat3 _obb_quat_axes(vec4 p_q)
{
    const vec4 q = normalize(p_q);
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    return mat3(
        vec3(1.0f - 2.0f * (y * y + z * z), 2.0f * (x * y + w * z), 2.0f * (x * z - w * y)),
        vec3(2.0f * (x * y - w * z), 1.0f - 2.0f * (x * x + z * z), 2.0f * (y * z + w * x)),
        vec3(2.0f * (x * z + w * y), 2.0f * (y * z - w * x), 1.0f - 2.0f * (x * x + y * y)));
}

static uint32_t _obb_quantize_rotation(const mat3& p_axes, mat3& r_axes)
{
    glm::quat q = glm::normalize(glm::quat_cast(p_axes));
    if (q.w < 0.0f) q = -q;
    int8_t b[4];
    const float c[4] = { q.x, q.y, q.z, q.w };
    for (uint32_t i = 0; i < 4; i++) b[i] = (int8_t)glm::clamp((int)std::lround(c[i] * 127.0f), -127, 127);
    if (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0) b[3] = 127;
    r_axes = _obb_quat_axes(vec4(b[0], b[1], b[2], b[3]));
    return (uint32_t)(uint8_t)b[0] | ((uint32_t)(uint8_t)b[1] << 8) | ((uint32_t)(uint8_t)b[2] << 16) | ((uint32_t)(uint8_t)b[3] << 24);
}

static mat3 _obb_pca(const std::vector<vec3>& p_points)
{
    vec3 mean(0.0f);
    for (const vec3& p : p_points) mean += p;
    mean /= (float)p_points.size();
    mat3 a(0.0f);
    for (const vec3& p : p_points) {
        const vec3 d = p - mean;
        a += glm::outerProduct(d, d);
    }
    mat3 v(1.0f);
    for (uint32_t sweep = 0; sweep < 32; sweep++) {
        const float off = a[1][0] * a[1][0] + a[2][0] * a[2][0] + a[2][1] * a[2][1];
        if (off < 1e-20f) break;
        static const int PAIRS[3][2] = { { 0, 1 }, { 0, 2 }, { 1, 2 } };
        for (const auto& pq : PAIRS) {
            const int p = pq[0], q = pq[1];
            if (std::fabs(a[q][p]) < 1e-30f) continue;
            const float theta = (a[q][q] - a[p][p]) / (2.0f * a[q][p]);
            const float t = (theta >= 0.0f ? 1.0f : -1.0f) / (std::fabs(theta) + std::sqrt(theta * theta + 1.0f));
            const float c = 1.0f / std::sqrt(t * t + 1.0f);
            const float s = t * c;
            mat3 j(1.0f);
            j[p][p] = c;
            j[q][q] = c;
            j[q][p] = s;
            j[p][q] = -s;
            a = glm::transpose(j) * a * j;
            v = v * j;
        }
    }
    const vec3 eig(a[0][0], a[1][1], a[2][2]);
    int order[3] = { 0, 1, 2 };
    std::sort(order, order + 3, [&](int l, int r) { return eig[l] > eig[r]; });
    mat3 axes(normalize(v[order[0]]), normalize(v[order[1]]), vec3(0.0f));
    axes[2] = normalize(glm::cross(axes[0], axes[1]));
    axes[1] = glm::cross(axes[2], axes[0]);
    return axes;
}

static void _obb_extent(const std::vector<vec3>& p_points, const mat3& p_axes, vec3& r_min, vec3& r_max)
{
    r_min = vec3(FLT_MAX);
    r_max = vec3(-FLT_MAX);
    const mat3 t = glm::transpose(p_axes);
    for (const vec3& p : p_points) {
        const vec3 l = t * p;
        r_min = glm::min(r_min, l);
        r_max = glm::max(r_max, l);
    }
}

static void _meshlet_obb(const std::vector<vec3>& p_points, vec3 p_pos_min, vec3 p_pos_extent, uint32_t r_bounds[MESH_MESHLET_BOUNDS_WORDS])
{
    std::memset(r_bounds, 0, sizeof(uint32_t) * MESH_MESHLET_BOUNDS_WORDS);
    if (p_points.empty()) {
        r_bounds[3] = 127u << 24;
        return;
    }

    std::vector<mat3> candidates;
    candidates.push_back(mat3(1.0f));
    if (p_points.size() >= 3) {
        const mat3 pca = _obb_pca(p_points);
        for (uint32_t k = 0; k < OBB_SPIN_STEPS; k++) {
            const float angle = glm::half_pi<float>() * (float)k / (float)OBB_SPIN_STEPS;
            const mat3 spin = mat3(glm::rotate(mat4(1.0f), angle, pca[0]));
            candidates.push_back(spin * pca);
        }
    }

    float best_area = FLT_MAX;
    uint32_t best_rot = 0;
    mat3 best_axes(1.0f);
    for (const mat3& c : candidates) {
        mat3 axes;
        const uint32_t rot = _obb_quantize_rotation(c, axes);
        vec3 lo, hi;
        _obb_extent(p_points, axes, lo, hi);
        const vec3 e = hi - lo;
        const float area = e.x * e.y + e.y * e.z + e.z * e.x;
        if (area < best_area) {
            best_area = area;
            best_rot = rot;
            best_axes = axes;
        }
    }

    vec3 lo, hi;
    _obb_extent(p_points, best_axes, lo, hi);
    const vec3 center = best_axes * ((lo + hi) * 0.5f);
    u16vec3 cq(0);
    vec3 qcenter = p_pos_min;
    for (int i = 0; i < 3; i++) {
        if (p_pos_extent[i] <= 0.0f) continue;
        const float n = glm::clamp((center[i] - p_pos_min[i]) / p_pos_extent[i], 0.0f, 1.0f);
        cq[i] = (uint16_t)std::lround(n * 65535.0f);
        qcenter[i] = p_pos_min[i] + (float)cq[i] / 65535.0f * p_pos_extent[i];
    }

    vec3 half(0.0f);
    const mat3 t = glm::transpose(best_axes);
    for (const vec3& p : p_points) half = glm::max(half, glm::abs(t * (p - qcenter)));
    const float scale = length(p_pos_extent);
    u16vec3 hq(0);
    if (scale > 0.0f) {
        for (int i = 0; i < 3; i++) {
            const double q = std::ceil((double)half[i] / (double)scale * 65535.0) + OBB_EXTENT_MARGIN;
            hq[i] = (uint16_t)std::min(q, 65535.0);
        }
    }

    r_bounds[0] = (uint32_t)cq.x | ((uint32_t)cq.y << 16);
    r_bounds[1] = (uint32_t)cq.z | ((uint32_t)hq.x << 16);
    r_bounds[2] = (uint32_t)hq.y | ((uint32_t)hq.z << 16);
    r_bounds[3] = best_rot;
}

static const char* _split_meshlets(const std::vector<Meshlet>& p_in, const std::vector<uint32_t>& p_indices, uint32_t p_vertex_count, std::vector<Meshlet>& r_out)
{
    const uint32_t index_count = (uint32_t)p_indices.size();
    std::vector<uint32_t> stamp(p_vertex_count, UINT32_MAX);
    uint32_t chunk_id = 0;
    r_out.clear();
    r_out.reserve(p_in.size());
    for (const Meshlet& src : p_in) {
        if ((uint64_t)src.index_base + src.index_count > index_count) return "meshlet index range out of bounds";
        if (src.index_base % 3 != 0 || src.index_count % 3 != 0) return "meshlet index range not triangle aligned";
        if (src.index_count == 0) continue;
        if (src.index_count / 3 <= MESH_MESHLET_MAX_TRIS && src.index_count <= MESH_MESHLET_MAX_VERTS) {
            r_out.push_back(src);
            continue;
        }

        Meshlet chunk = src;
        chunk.index_count = 0;
        uint32_t chunk_verts = 0;
        chunk_id++;
        for (uint32_t i = 0; i < src.index_count; i += 3) {
            uint32_t fresh = 0;
            for (uint32_t k = 0; k < 3; k++) {
                if (stamp[p_indices[src.index_base + i + k]] != chunk_id) fresh++;
            }
            if (chunk.index_count / 3 + 1 > MESH_MESHLET_MAX_TRIS || chunk_verts + fresh > MESH_MESHLET_MAX_VERTS) {
                r_out.push_back(chunk);
                chunk.index_base += chunk.index_count;
                chunk.index_count = 0;
                chunk_verts = 0;
                chunk_id++;
            }
            for (uint32_t k = 0; k < 3; k++) {
                const uint32_t v = p_indices[src.index_base + i + k];
                if (stamp[v] != chunk_id) {
                    stamp[v] = chunk_id;
                    chunk_verts++;
                }
            }
            chunk.index_count += 3;
        }
        if (chunk.index_count) r_out.push_back(chunk);
    }
    return nullptr;
}

uint32_t mesh_lod_vertex_offset(const MeshData& p_data, const MeshPage& p_page, const MeshMeshlet& p_meshlet)
{
    const MeshPage& first = p_data.pages[p_data.lods[p_meshlet.lod].page_first];
    return p_page.vertex_first + p_meshlet.vertex_offset - first.vertex_first;
}

std::vector<MeshLod> mesh_gpu_lods(const MeshData& p_data)
{
    std::vector<MeshLod> lods = p_data.lods;
    for (MeshLod& lod : lods) {
        lod.vertex_count = 0;
        for (uint32_t p = lod.page_first; p < lod.page_first + lod.page_count; p++) lod.vertex_count += p_data.pages[p].vertex_count;
    }
    return lods;
}

const char* mesh_build(const MeshSource& p_src, MeshData& r_data)
{
    r_data = {};
    const uint32_t vertex_count = (uint32_t)p_src.positions.size();
    if (vertex_count == 0 || p_src.attributes.size() != vertex_count) return "bad vertex streams";
    if (!p_src.skin.empty() && p_src.skin.size() != vertex_count) return "bad skin stream";
    if (p_src.indices.empty() || p_src.indices.size() % 3 != 0) return "bad index count";
    const uint32_t src_tri_count = (uint32_t)p_src.indices.size() / 3;
    if (p_src.tri_slots.size() != src_tri_count) return "bad triangle slot count";
    if (p_src.slot_count == 0) return "mesh has no material slots";
    for (uint32_t v : p_src.indices) if (v >= vertex_count) return "index out of range";
    for (uint32_t s : p_src.tri_slots) if (s >= p_src.slot_count) return "triangle slot out of range";

    std::vector<MeshSourceLod> src_lods = p_src.lods;
    std::vector<Meshlet> input = p_src.meshlets;
    if (input.empty()) {
        input.push_back(Meshlet{ 0u, (uint32_t)p_src.indices.size(), p_src.bounds_sphere, 0u, 0u });
        src_lods = { MeshSourceLod{ 0u, 1u, 0.0f, 0u } };
    }
    if (src_lods.empty() || src_lods.size() > MESH_MAX_LODS) return "bad lod count";
    {
        uint32_t at = 0;
        for (uint32_t l = 0; l < (uint32_t)src_lods.size(); l++) {
            const MeshSourceLod& sl = src_lods[l];
            if (sl.meshlet_first != at || sl.meshlet_count == 0 || (uint64_t)sl.meshlet_first + sl.meshlet_count > input.size()) return "lod meshlet ranges are not contiguous";
            if ((sl.flags & MESH_LOD_FLAG_PROXY) && l + 1 != src_lods.size()) return "proxy must be the last lod";
            for (uint32_t i = sl.meshlet_first; i < sl.meshlet_first + sl.meshlet_count; i++) input[i].lod = l;
            at += sl.meshlet_count;
        }
        if (at != input.size()) return "lods do not cover the meshlets";
    }
    const uint32_t lod_count = (uint32_t)src_lods.size();

    std::vector<Meshlet> meshlets;
    if (const char* why = _split_meshlets(input, p_src.indices, vertex_count, meshlets)) return why;
    if (meshlets.empty()) return "mesh has no meshlets";

    const bool skinned = !p_src.skin.empty();
    const bool wide = p_src.slot_count > MESH_LOCAL_SLOT_OVERFLOW;
    const uint32_t meshlet_count = (uint32_t)meshlets.size();

    struct Local {
        uint32_t vertex_first, vertex_count;
        uint32_t tri_first, tri_count;
        uint32_t slot;
        uint32_t bounds[MESH_MESHLET_BOUNDS_WORDS];
    };
    std::vector<Local> local(meshlet_count);
    std::vector<uint32_t> local_vertices;
    std::vector<uint32_t> local_tris;
    std::vector<uint32_t> local_slots;
    local_vertices.reserve(p_src.indices.size() / 2);
    local_tris.reserve(p_src.indices.size() / 3);
    {
        std::vector<vec3> obb_points;
        obb_points.reserve(MESH_MESHLET_MAX_VERTS);
        std::vector<uint32_t> stamp(vertex_count, UINT32_MAX);
        std::vector<uint8_t> local_of(vertex_count, 0);
        for (uint32_t ci = 0; ci < meshlet_count; ci++) {
            const Meshlet& cl = meshlets[ci];
            Local& l = local[ci];
            l.vertex_first = (uint32_t)local_vertices.size();
            l.tri_first = (uint32_t)local_tris.size();
            l.tri_count = cl.index_count / 3;
            if (l.tri_count > MESH_MESHLET_MAX_TRIS) return "meshlet has too many triangles";
            uint32_t uniform = p_src.tri_slots[cl.index_base / 3];
            for (uint32_t i = 0; i < cl.index_count; i += 3) {
                uint32_t packed = 0;
                for (uint32_t k = 0; k < 3; k++) {
                    const uint32_t v = p_src.indices[cl.index_base + i + k];
                    if (stamp[v] != ci) {
                        const uint32_t n = (uint32_t)local_vertices.size() - l.vertex_first;
                        if (n >= MESH_MESHLET_MAX_VERTS) return "meshlet has too many unique vertices";
                        stamp[v] = ci;
                        local_of[v] = (uint8_t)n;
                        local_vertices.push_back(v);
                    }
                    packed |= (uint32_t)local_of[v] << (8 * k);
                }
                const uint32_t slot = p_src.tri_slots[(cl.index_base + i) / 3];
                local_tris.push_back(packed | (std::min(slot, MESH_LOCAL_SLOT_OVERFLOW) << 24));
                if (wide) local_slots.push_back(slot);
                if (slot != uniform) uniform = MESH_MESHLET_SLOT_MIXED;
            }
            l.vertex_count = (uint32_t)local_vertices.size() - l.vertex_first;
            l.slot = uniform < MESH_LOCAL_SLOT_OVERFLOW ? uniform : MESH_MESHLET_SLOT_MIXED;

            obb_points.clear();
            for (uint32_t i = 0; i < l.vertex_count; i++) {
                const vec3 q = vec3(p_src.positions[local_vertices[l.vertex_first + i]].position);
                obb_points.push_back(p_src.pos_min + q / 65535.0f * p_src.pos_extent);
            }
            _meshlet_obb(obb_points, p_src.pos_min, p_src.pos_extent, l.bounds);
        }
    }

    auto meshlet_bytes = [&](uint32_t ci) {
        size_t b = sizeof(MeshMeshlet) + (size_t)local[ci].tri_count * sizeof(uint32_t) + (size_t)local[ci].vertex_count * sizeof(MeshletVertex);
        if (skinned) b += (size_t)local[ci].vertex_count * sizeof(SkinVertex);
        if (wide) b += (size_t)local[ci].tri_count * sizeof(uint32_t);
        return b;
    };

    // Per LOD meshlet lists, morton ordered so a page holds spatially close meshlets.
    std::vector<std::vector<uint32_t>> by_lod(lod_count);
    for (uint32_t ci = 0; ci < meshlet_count; ci++) by_lod[meshlets[ci].lod].push_back(ci);
    for (std::vector<uint32_t>& list : by_lod) {
        std::stable_sort(list.begin(), list.end(), [&](uint32_t a, uint32_t b) {
            return _morton(vec3(meshlets[a].cull_sphere), p_src.pos_min, p_src.pos_extent) < _morton(vec3(meshlets[b].cull_sphere), p_src.pos_min, p_src.pos_extent);
        });
    }

    // Coarse first: proxy, LODn .. LOD0. The resident tail (proxy + coarsest render LOD) becomes a page prefix.
    r_data.lods.resize(lod_count);
    const bool has_proxy = (src_lods.back().flags & MESH_LOD_FLAG_PROXY) != 0;
    const uint32_t tail_lods = has_proxy && lod_count > 1 ? 2u : 1u;
    for (uint32_t step = 0; step < lod_count; step++) {
        const uint32_t l = lod_count - 1 - step;
        MeshLod& out_lod = r_data.lods[l];
        out_lod.meshlet_first = (uint32_t)r_data.meshlets.size();
        out_lod.page_first = (uint32_t)r_data.pages.size();
        out_lod.error = l == 0 ? 0.0f : src_lods[l].error;
        out_lod.flags = src_lods[l].flags;
        const std::vector<uint32_t>& list = by_lod[l];
        size_t i = 0;
        while (i < list.size()) {
            MeshPage page{};
            page.meshlet_first = (uint32_t)r_data.meshlets.size();
            page.tri_first = (uint32_t)r_data.local_tris.size();
            page.vertex_first = (uint32_t)r_data.vertices.size();
            size_t page_bytes = 0;
            while (i < list.size()) {
                const uint32_t ci = list[i];
                const size_t bytes = meshlet_bytes(ci);
                if (page_bytes > 0 && page_bytes + bytes > MESH_PAGE_BYTES) break;
                page_bytes += bytes;
                const Meshlet& c = meshlets[ci];
                const Local& lc = local[ci];
                MeshMeshlet out{};
                out.cull_sphere = c.cull_sphere;
                out.lod = l;
                out.tri_offset = (uint32_t)r_data.local_tris.size() - page.tri_first;
                out.vertex_offset = (uint32_t)r_data.vertices.size() - page.vertex_first;
                out.tri_count = lc.tri_count;
                out.vertex_count = lc.vertex_count;
                out.slot = lc.slot;
                std::memcpy(out.bounds, lc.bounds, sizeof(out.bounds));
                r_data.meshlets.push_back(out);
                r_data.local_tris.insert(r_data.local_tris.end(), local_tris.begin() + lc.tri_first, local_tris.begin() + lc.tri_first + lc.tri_count);
                if (wide) r_data.tri_slots.insert(r_data.tri_slots.end(), local_slots.begin() + lc.tri_first, local_slots.begin() + lc.tri_first + lc.tri_count);
                for (uint32_t v = 0; v < lc.vertex_count; v++) {
                    const uint32_t g = local_vertices[lc.vertex_first + v];
                    r_data.vertices.push_back(MeshletVertex{ p_src.positions[g], p_src.attributes[g] });
                    if (skinned) r_data.skin.push_back(p_src.skin[g]);
                }
                out_lod.tri_count += lc.tri_count;
                i++;
            }
            page.meshlet_count = (uint32_t)r_data.meshlets.size() - page.meshlet_first;
            page.tri_count = (uint32_t)r_data.local_tris.size() - page.tri_first;
            page.vertex_count = (uint32_t)r_data.vertices.size() - page.vertex_first;
            r_data.pages.push_back(page);
        }
        out_lod.meshlet_count = (uint32_t)r_data.meshlets.size() - out_lod.meshlet_first;
        out_lod.page_count = (uint32_t)r_data.pages.size() - out_lod.page_first;
        out_lod.vertex_count = (uint32_t)r_data.vertices.size() - r_data.pages[out_lod.page_first].vertex_first;
        if (step + 1 == tail_lods) r_data.header.root_page_count = (uint32_t)r_data.pages.size();
    }

    MeshPayloadHeader& h = r_data.header;
    h.flags = (uint32_t)((skinned ? MeshFlags::SKINNED : MeshFlags::NONE) | (wide ? MeshFlags::WIDE_SLOTS : MeshFlags::NONE));
    h.slot_count = p_src.slot_count;
    h.source_vertex_count = vertex_count;
    h.lod0_tri_count = r_data.lods[0].tri_count;
    h.meshlet_count = (uint32_t)r_data.meshlets.size();
    h.tri_count = (uint32_t)r_data.local_tris.size();
    h.vertex_count = (uint32_t)r_data.vertices.size();
    h.lod_count = lod_count;
    h.page_count = (uint32_t)r_data.pages.size();
    h.pos_min = p_src.pos_min;
    h.pos_extent = p_src.pos_extent;
    h.uv_min = p_src.uv_min;
    h.uv_extent = p_src.uv_extent;
    h.bounds_sphere = p_src.bounds_sphere;
    r_data.rig = p_src.rig;
    return mesh_validate(r_data);
}

const char* mesh_validate_tables(const MeshData& p_data)
{
    const MeshPayloadHeader& h = p_data.header;
    if (h.slot_count == 0) return "mesh has no material slots";
    if (h.meshlet_count == 0 || h.page_count == 0 || h.lod_count == 0) return "mesh has no meshlets";
    if (h.lod_count > MESH_MAX_LODS) return "too many lods";
    if (p_data.meshlets.size() != h.meshlet_count || p_data.lods.size() != h.lod_count || p_data.pages.size() != h.page_count) return "table sizes disagree with the header";
    if (h.root_page_count == 0 || h.root_page_count > h.page_count) return "bad root page count";

    uint32_t meshlet_at = 0, tri_at = 0, vertex_at = 0;
    for (const MeshPage& page : p_data.pages) {
        if (page.meshlet_first != meshlet_at || page.tri_first != tri_at || page.vertex_first != vertex_at) return "pages are not contiguous";
        if (page.meshlet_count == 0) return "empty page";
        if ((uint64_t)page.meshlet_first + page.meshlet_count > h.meshlet_count || (uint64_t)page.tri_first + page.tri_count > h.tri_count || (uint64_t)page.vertex_first + page.vertex_count > h.vertex_count) return "page range out of bounds";
        const uint32_t page_lod = p_data.meshlets[page.meshlet_first].lod;
        for (uint32_t ci = page.meshlet_first; ci < page.meshlet_first + page.meshlet_count; ci++) {
            const MeshMeshlet& c = p_data.meshlets[ci];
            if (c.tri_count == 0 || c.tri_count > MESH_MESHLET_MAX_TRIS || c.vertex_count > MESH_MESHLET_MAX_VERTS) return "meshlet size out of range";
            if ((uint64_t)c.tri_offset + c.tri_count > page.tri_count || (uint64_t)c.vertex_offset + c.vertex_count > page.vertex_count) return "meshlet range outside its page";
            if (c.lod != page_lod) return "page spans more than one lod";
            if (c.slot != MESH_MESHLET_SLOT_MIXED && c.slot >= h.slot_count) return "meshlet slot out of range";
        }
        meshlet_at += page.meshlet_count;
        tri_at += page.tri_count;
        vertex_at += page.vertex_count;
    }
    if (meshlet_at != h.meshlet_count || tri_at != h.tri_count || vertex_at != h.vertex_count) return "pages do not cover the mesh";

    for (uint32_t l = 0; l < h.lod_count; l++) {
        const MeshLod& lod = p_data.lods[l];
        if (lod.meshlet_count == 0 || lod.page_count == 0) return "empty lod";
        if ((uint64_t)lod.page_first + lod.page_count > h.page_count || (uint64_t)lod.meshlet_first + lod.meshlet_count > h.meshlet_count) return "lod range out of bounds";
        if (p_data.pages[lod.page_first].meshlet_first != lod.meshlet_first) return "lod pages and meshlets disagree";
        const MeshPage& last = p_data.pages[lod.page_first + lod.page_count - 1];
        if (last.meshlet_first + last.meshlet_count != lod.meshlet_first + lod.meshlet_count) return "lod pages and meshlets disagree";
        if (p_data.meshlets[lod.meshlet_first].lod != l) return "lod meshlets carry the wrong lod";
        if ((lod.flags & MESH_LOD_FLAG_PROXY) && l + 1 != h.lod_count) return "proxy must be the last lod";
    }
    // The resident tail has to hold the coarsest render lod, so there is always something to draw.
    const MeshLod& coarsest = p_data.lods[(p_data.lods.back().flags & MESH_LOD_FLAG_PROXY) && h.lod_count > 1 ? h.lod_count - 2 : h.lod_count - 1];
    if (coarsest.page_first + coarsest.page_count > h.root_page_count) return "coarsest lod is not resident";
    return nullptr;
}

const char* mesh_validate_page(const MeshData& p_tables, uint32_t p_page, const MeshPageData& p_data)
{
    const MeshPayloadHeader& h = p_tables.header;
    if (p_page >= p_tables.pages.size()) return "page out of range";
    const MeshPage& page = p_tables.pages[p_page];
    const bool skinned = p_tables.skinned();
    const bool wide = p_tables.wide_slots();
    if (p_data.tris.size() != page.tri_count || p_data.vertices.size() != page.vertex_count) return "page data size mismatch";
    if (p_data.skin.size() != (skinned ? page.vertex_count : 0u) || p_data.tri_slots.size() != (wide ? page.tri_count : 0u)) return "page stream size mismatch";
    for (uint32_t ci = page.meshlet_first; ci < page.meshlet_first + page.meshlet_count; ci++) {
        const MeshMeshlet& c = p_tables.meshlets[ci];
        for (uint32_t t = c.tri_offset; t < c.tri_offset + c.tri_count; t++) {
            const uint32_t lt = p_data.tris[t];
            if ((lt & 0xFFu) >= c.vertex_count || ((lt >> 8) & 0xFFu) >= c.vertex_count || ((lt >> 16) & 0xFFu) >= c.vertex_count) return "local index out of range";
            const uint32_t slot = lt >> 24;
            if (slot == MESH_LOCAL_SLOT_OVERFLOW) {
                if (!wide || p_data.tri_slots[t] >= h.slot_count) return "triangle slot out of range";
            } else if (slot >= h.slot_count) {
                return "triangle slot out of range";
            }
        }
    }
    return nullptr;
}

void mesh_page_slice(const MeshData& p_data, uint32_t p_page, MeshPageData& r_out)
{
    const MeshPage& page = p_data.pages[p_page];
    r_out.tris.assign(p_data.local_tris.begin() + page.tri_first, p_data.local_tris.begin() + page.tri_first + page.tri_count);
    r_out.vertices.assign(p_data.vertices.begin() + page.vertex_first, p_data.vertices.begin() + page.vertex_first + page.vertex_count);
    r_out.skin.clear();
    r_out.tri_slots.clear();
    if (p_data.skinned()) r_out.skin.assign(p_data.skin.begin() + page.vertex_first, p_data.skin.begin() + page.vertex_first + page.vertex_count);
    if (p_data.wide_slots()) r_out.tri_slots.assign(p_data.tri_slots.begin() + page.tri_first, p_data.tri_slots.begin() + page.tri_first + page.tri_count);
}

static uint32_t _bits_for(uint32_t p_range)
{
    uint32_t bits = 0;
    while (bits < 32 && (p_range >> bits) != 0) bits++;
    return bits;
}

struct BitWriter
{
    std::vector<uint32_t>& words;
    uint64_t bit;

    BitWriter(std::vector<uint32_t>& r_words) : words(r_words), bit((uint64_t)r_words.size() * 32) {}

    void put(uint32_t p_value, uint32_t p_count)
    {
        if (p_count == 0) return;
        const size_t need = (size_t)((bit + p_count + 31) / 32);
        if (words.size() < need) words.resize(need, 0u);
        const size_t w = (size_t)(bit >> 5);
        const uint32_t s = (uint32_t)(bit & 31);
        const uint32_t v = p_count >= 32 ? p_value : p_value & ((1u << p_count) - 1u);
        words[w] |= v << s;
        if (s + p_count > 32) words[w + 1] |= v >> (32 - s);
        bit += p_count;
    }
};

static uint32_t _quantize_normal(int16_t p_snorm)
{
    const float n = glm::clamp((float)p_snorm / 32767.0f, -1.0f, 1.0f);
    const float scale = (float)((1u << MESH_NORMAL_BITS) - 1u);
    return (uint32_t)glm::round((n * 0.5f + 0.5f) * scale);
}

void mesh_pack_page(const MeshData& p_tables, uint32_t p_page, const MeshPageData& p_data, MeshPackedPage& r_out)
{
    r_out.positions.clear();
    r_out.attributes.clear();
    r_out.skin.clear();
    r_out.meshlets.clear();
    r_out.cones.clear();
    const MeshPage& page = p_tables.pages[p_page];
    const MeshPayloadHeader& h = p_tables.header;
    const bool skinned = p_tables.skinned() && p_data.skin.size() == p_data.vertices.size();
    r_out.meshlets.resize(page.meshlet_count);
    r_out.cones.assign(page.meshlet_count, MESH_CONE_NONE);
    std::vector<float> cone_points;
    std::vector<unsigned int> cone_indices;

    for (uint32_t i = 0; i < page.meshlet_count; i++) {
        const MeshMeshlet& c = p_tables.meshlets[page.meshlet_first + i];
        MeshMeshletStreams& s = r_out.meshlets[i];
        const MeshletVertex* verts = p_data.vertices.data() + c.vertex_offset;

        u16vec3 lo(UINT16_MAX), hi(0);
        u16vec2 uv_lo(UINT16_MAX), uv_hi(0);
        for (uint32_t v = 0; v < c.vertex_count; v++) {
            lo = glm::min(lo, verts[v].position.position);
            hi = glm::max(hi, verts[v].position.position);
            uv_lo = glm::min(uv_lo, verts[v].attributes.uv);
            uv_hi = glm::max(uv_hi, verts[v].attributes.uv);
        }
        if (c.vertex_count == 0) {
            lo = hi = u16vec3(0);
            uv_lo = uv_hi = u16vec2(0);
        }
        const uint32_t px = _bits_for(hi.x - lo.x), py = _bits_for(hi.y - lo.y), pz = _bits_for(hi.z - lo.z);
        const uint32_t pu = _bits_for(uv_hi.x - uv_lo.x), pv = _bits_for(uv_hi.y - uv_lo.y);

        s.position = (uint32_t)r_out.positions.size();
        s.attribute = (uint32_t)r_out.attributes.size();
        s.skin = (uint32_t)r_out.skin.size();
        s.pos_lo_xy = (uint32_t)lo.x | ((uint32_t)lo.y << 16);
        s.pos_lo_z_count = (uint32_t)lo.z | (c.vertex_count << 16);
        s.uv_lo = (uint32_t)uv_lo.x | ((uint32_t)uv_lo.y << 16);
        s.bits = px | (py << 5) | (pz << 10) | (pu << 15) | (pv << 20);
        s.skin_format = 0;

        if (c.tri_count > 0 && c.vertex_count > 0 && (uint64_t)c.tri_offset + c.tri_count <= p_data.tris.size()) {
            cone_points.resize((size_t)c.vertex_count * 3);
            for (uint32_t v = 0; v < c.vertex_count; v++) {
                const vec3 pos = h.pos_min + vec3(verts[v].position.position) / 65535.0f * h.pos_extent;
                cone_points[(size_t)v * 3 + 0] = pos.x;
                cone_points[(size_t)v * 3 + 1] = pos.y;
                cone_points[(size_t)v * 3 + 2] = pos.z;
            }
            cone_indices.resize((size_t)c.tri_count * 3);
            for (uint32_t t = 0; t < c.tri_count; t++) {
                const uint32_t lt = p_data.tris[c.tri_offset + t];
                cone_indices[(size_t)t * 3 + 0] = lt & 0xFFu;
                cone_indices[(size_t)t * 3 + 1] = (lt >> 8) & 0xFFu;
                cone_indices[(size_t)t * 3 + 2] = (lt >> 16) & 0xFFu;
            }
            const meshopt_Bounds b = meshopt_computeClusterBounds(cone_indices.data(), cone_indices.size(), cone_points.data(), c.vertex_count, sizeof(float) * 3);
            if (b.cone_cutoff_s8 < 127) r_out.cones[i] = (uint32_t)(uint8_t)b.cone_axis_s8[0] | ((uint32_t)(uint8_t)b.cone_axis_s8[1] << 8) | ((uint32_t)(uint8_t)b.cone_axis_s8[2] << 16) | ((uint32_t)(uint8_t)b.cone_cutoff_s8 << 24);
        }

        BitWriter pw(r_out.positions);
        BitWriter aw(r_out.attributes);
        for (uint32_t v = 0; v < c.vertex_count; v++) {
            const u16vec3 q = verts[v].position.position;
            pw.put(q.x - lo.x, px);
            pw.put(q.y - lo.y, py);
            pw.put(q.z - lo.z, pz);
            const VertexAttributes& a = verts[v].attributes;
            aw.put(_quantize_normal(a.normal.x), MESH_NORMAL_BITS);
            aw.put(_quantize_normal(a.normal.y), MESH_NORMAL_BITS);
            aw.put(a.uv.x - uv_lo.x, pu);
            aw.put(a.uv.y - uv_lo.y, pv);
        }

        if (!skinned) continue;
        const SkinVertex* skin = p_data.skin.data() + c.vertex_offset;
        uint32_t influences = 1, joint_lo = 255, joint_hi = 0;
        for (uint32_t v = 0; v < c.vertex_count; v++) {
            uint32_t n = 0;
            for (int k = 0; k < 4; k++) {
                if (skin[v].weights[k] == 0) continue;
                n++;
                joint_lo = std::min<uint32_t>(joint_lo, skin[v].joints[k]);
                joint_hi = std::max<uint32_t>(joint_hi, skin[v].joints[k]);
            }
            influences = std::max(influences, n);
        }
        if (joint_lo > joint_hi) joint_lo = joint_hi = 0;
        const uint32_t joint_bits = _bits_for(joint_hi - joint_lo);
        s.skin_format = influences | (joint_bits << 3) | (joint_lo << 8);

        BitWriter sw(r_out.skin);
        for (uint32_t v = 0; v < c.vertex_count; v++) {
            uint32_t joints[4] = { joint_lo, joint_lo, joint_lo, joint_lo };
            uint32_t weights[4] = {};
            uint32_t n = 0;
            for (int k = 0; k < 4; k++) {
                if (skin[v].weights[k] == 0) continue;
                uint32_t at = n++;
                while (at > 0 && weights[at - 1] < skin[v].weights[k]) {
                    joints[at] = joints[at - 1];
                    weights[at] = weights[at - 1];
                    at--;
                }
                joints[at] = skin[v].joints[k];
                weights[at] = skin[v].weights[k];
            }
            for (uint32_t k = 0; k < influences; k++) sw.put(joints[k] - joint_lo, joint_bits);
            for (uint32_t k = 0; k + 1 < influences; k++) sw.put(weights[k], MESH_WEIGHT_BITS);
        }
    }

    r_out.positions.resize(r_out.positions.size() + MESH_STREAM_PAD_WORDS, 0u);
    r_out.attributes.resize(r_out.attributes.size() + MESH_STREAM_PAD_WORDS, 0u);
    if (skinned) r_out.skin.resize(r_out.skin.size() + MESH_STREAM_PAD_WORDS, 0u);
}

const char* mesh_validate(const MeshData& p_data)
{
    if (const char* why = mesh_validate_tables(p_data)) return why;
    const MeshPayloadHeader& h = p_data.header;
    if (!p_data.has_page_data()) return "mesh has no page data";
    if (p_data.skin.size() != (p_data.skinned() ? h.vertex_count : 0u)) return "skin stream size disagrees with the header";
    if (p_data.tri_slots.size() != (p_data.wide_slots() ? h.tri_count : 0u)) return "wide slot table size disagrees with the header";
    MeshPageData page;
    for (uint32_t p = 0; p < h.page_count; p++) {
        mesh_page_slice(p_data, p, page);
        if (const char* why = mesh_validate_page(p_data, p, page)) return why;
    }
    return nullptr;
}

template <class T>
static void _append(std::vector<uint8_t>& r_out, const T* p_data, size_t p_count)
{
    if (p_count == 0) return;
    const size_t at = r_out.size();
    r_out.resize(at + p_count * sizeof(T));
    std::memcpy(r_out.data() + at, p_data, p_count * sizeof(T));
}

template <class T>
static uint32_t _encode(std::vector<uint8_t>& r_out, const T* p_data, size_t p_count)
{
    static_assert(sizeof(T) % 4 == 0 && sizeof(T) <= 256, "meshopt vertex codec stride");
    if (p_count == 0) return 0;
    const size_t at = r_out.size();
    r_out.resize(at + meshopt_encodeVertexBufferBound(p_count, sizeof(T)));
    const size_t n = meshopt_encodeVertexBufferLevel(r_out.data() + at, r_out.size() - at, p_data, p_count, sizeof(T), 3, 1);
    r_out.resize(at + n);
    return (uint32_t)n;
}

template <class T>
static bool _decode(const uint8_t* p_src, size_t p_bytes, size_t p_count, std::vector<T>& r_out)
{
    r_out.resize(p_count);
    if (p_count == 0) return p_bytes == 0;
    return p_bytes > 0 && meshopt_decodeVertexBuffer(r_out.data(), p_count, sizeof(T), p_src, p_bytes) == 0;
}

const char* mesh_validate_sdf(const std::vector<uint32_t>& p_words)
{
    if (p_words.empty()) return nullptr;
    const uint64_t total = p_words.size();
    if (total < MESH_SDF_HEADER_WORDS) return "truncated sdf header";
    MeshSdfHeader sh;
    std::memcpy(&sh, p_words.data(), sizeof(sh));
    const uvec3 d = mesh_sdf_unpack_dims(sh.dims);
    if (d.x < 2 || d.y < 2 || d.z < 2 || !(sh.voxel > 0.0f) || !(sh.unit > 0.0f)) return "bad sdf";
    if (sh.data_offset < MESH_SDF_HEADER_WORDS || (uint64_t)sh.data_offset + (uint64_t)d.x * d.y * d.z > total) return "sdf samples out of bounds";
    return nullptr;
}

std::vector<MeshJointBox> mesh_build_joint_boxes(const MeshData& p_data)
{
    std::vector<MeshJointBox> boxes;
    const MeshPayloadHeader& ph = p_data.header;
    const bool wide = p_data.wide_slots();
    auto add = [&](uint32_t p_vertex, uint32_t p_slot) {
        if (p_vertex >= p_data.skin.size() || p_vertex >= p_data.vertices.size()) return;
        const SkinVertex& sv = p_data.skin[p_vertex];
        const vec3 pos = ph.pos_min + vec3(p_data.vertices[p_vertex].position.position) / 65535.0f * ph.pos_extent;
        for (int k = 0; k < 4; k++) {
            if (sv.weights[k] == 0) continue;
            const uint32_t j = sv.joints[k];
            if (j >= boxes.size()) boxes.resize(j + 1, MeshJointBox{ vec3(FLT_MAX), vec3(-FLT_MAX), 0u });
            boxes[j].min = glm::min(boxes[j].min, pos);
            boxes[j].max = glm::max(boxes[j].max, pos);
            if (p_slot < 32u) boxes[j].slots |= 1u << p_slot;
        }
    };
    for (const MeshPage& page : p_data.pages) {
        for (uint32_t ci = page.meshlet_first; ci < page.meshlet_first + page.meshlet_count && ci < p_data.meshlets.size(); ci++) {
            const MeshMeshlet& cl = p_data.meshlets[ci];
            const uint32_t vertex_base = page.vertex_first + cl.vertex_offset;
            for (uint32_t t = 0; t < cl.tri_count; t++) {
                const uint32_t ti = page.tri_first + cl.tri_offset + t;
                if (ti >= p_data.local_tris.size()) break;
                const uint32_t lt = p_data.local_tris[ti];
                uint32_t slot = lt >> 24u;
                if (slot == MESH_LOCAL_SLOT_OVERFLOW && wide && ti < p_data.tri_slots.size()) slot = p_data.tri_slots[ti];
                add(vertex_base + (lt & 0xFFu), slot);
                add(vertex_base + ((lt >> 8u) & 0xFFu), slot);
                add(vertex_base + ((lt >> 16u) & 0xFFu), slot);
            }
        }
    }
    return boxes;
}

bool mesh_write(const std::filesystem::path& p_bin, Guid p_guid, const MeshData& p_data)
{
    const bool skinned = p_data.skinned();
    const bool wide = p_data.wide_slots();
    if (!p_data.has_page_data()) return false;

    std::string rig_names;
    for (const std::string& n : p_data.rig.joints) {
        rig_names.append(n);
        rig_names.push_back('\0');
    }
    rig_names.resize((rig_names.size() + MESH_RIG_ALIGN - 1) / MESH_RIG_ALIGN * MESH_RIG_ALIGN, '\0');
    const MeshRigHeader rig{ p_data.rig.skeleton, (uint32_t)p_data.rig.joints.size(), (uint32_t)rig_names.size() };
    const size_t rig_bytes = skinned ? mesh_rig_bytes(rig) : 0;

    std::vector<MeshPage> pages = p_data.pages;
    std::vector<uint8_t> blobs;
    for (MeshPage& page : pages) {
        const size_t start = blobs.size();
        page.tri_bytes = _encode(blobs, p_data.local_tris.data() + page.tri_first, page.tri_count);
        page.vertex_bytes = _encode(blobs, p_data.vertices.data() + page.vertex_first, page.vertex_count);
        page.skin_bytes = skinned ? _encode(blobs, p_data.skin.data() + page.vertex_first, page.vertex_count) : 0u;
        if (wide) _encode(blobs, p_data.tri_slots.data() + page.tri_first, page.tri_count);
        page.size = (uint32_t)(blobs.size() - start);
        page.offset = start;
    }

    std::vector<uint8_t> resident;
    _append(resident, p_data.lods.data(), p_data.lods.size());
    const size_t pages_at = resident.size();
    _append(resident, pages.data(), pages.size());
    _append(resident, p_data.meshlets.data(), p_data.meshlets.size());

    const std::vector<MeshJointBox> joint_boxes = skinned ? mesh_build_joint_boxes(p_data) : std::vector<MeshJointBox>{};
    const size_t joint_box_bytes = joint_boxes.size() * sizeof(MeshJointBox);

    MeshPayloadHeader header = p_data.header;
    header.section_count = 7;

    const uint64_t sections_at = sizeof(AssetHeader) + sizeof(MeshPayloadHeader) + rig_bytes;
    const uint64_t resident_at = sections_at + header.section_count * sizeof(MeshSection);
    const uint64_t blobs_at = resident_at + resident.size();
    const uint64_t joint_boxes_at = blobs_at + blobs.size();
    const uint64_t skeleton_at = joint_boxes_at + joint_box_bytes;
    const uint64_t sdf_at = skeleton_at + p_data.skeleton.size();
    const uint64_t sdf_bytes = p_data.sdf.size() * sizeof(uint32_t);
    const uint64_t materials_at = sdf_at + sdf_bytes;
    const uint64_t collision_at = materials_at;
    const uint64_t total = collision_at + p_data.collision.size();
    if (total > UINT32_MAX) {
        log_write("Mesh: '%s' would be over 4 GB.", p_bin.string().c_str());
        return false;
    }
    for (MeshPage& page : pages) page.offset += blobs_at;
    std::memcpy(resident.data() + pages_at, pages.data(), pages.size() * sizeof(MeshPage));

    const MeshSection sections[7] = {
        { MeshSectionType::RASTER_RESIDENT, 0, resident_at, resident.size() },
        { MeshSectionType::RASTER_PAGES, 0, blobs_at, blobs.size() },
        { MeshSectionType::JOINT_BOXES, 0, joint_boxes_at, joint_box_bytes },
        { MeshSectionType::SKELETON, 0, skeleton_at, p_data.skeleton.size() },
        { MeshSectionType::SDF, 0, sdf_at, sdf_bytes },
        { MeshSectionType::MATERIALS, 0, materials_at, 0 },
        { MeshSectionType::COLLISION, 0, collision_at, p_data.collision.size() },
    };

    AssetHeader ah{};
    ah.magic = BCON_MAGIC;
    ah.version = MESH_VERSION;
    ah.guid = p_guid;
    ah.type = AssetType::MESH;
    ah.payload_size = (uint32_t)(total - sizeof(AssetHeader));

    std::vector<uint8_t> out;
    out.reserve((size_t)total);
    _append(out, &ah, 1);
    _append(out, &header, 1);
    if (skinned) {
        _append(out, &rig, 1);
        _append(out, p_data.rig.inverse_binds.data(), p_data.rig.inverse_binds.size());
        _append(out, rig_names.data(), rig_names.size());
    }
    _append(out, sections, 7);
    _append(out, resident.data(), resident.size());
    _append(out, blobs.data(), blobs.size());
    _append(out, joint_boxes.data(), joint_boxes.size());
    _append(out, p_data.skeleton.data(), p_data.skeleton.size());
    _append(out, p_data.sdf.data(), p_data.sdf.size());
    _append(out, p_data.collision.data(), p_data.collision.size());
    if (out.size() != total) return false;

    std::error_code ec;
    std::filesystem::create_directories(p_bin.parent_path(), ec);
    return write_file_atomic(p_bin, out.data(), out.size());
}

template <class T>
static bool _read(const std::vector<uint8_t>& p_bytes, size_t& r_at, T* r_data, size_t p_count)
{
    const size_t n = p_count * sizeof(T);
    if (r_at + n > p_bytes.size() || r_at + n < r_at) return false;
    if (n) std::memcpy(r_data, p_bytes.data() + r_at, n);
    r_at += n;
    return true;
}

static bool _counts_sane(const MeshPayloadHeader& p_h)
{
    return p_h.meshlet_count <= (1u << 26) && p_h.tri_count <= (1u << 28) && p_h.vertex_count <= (1u << 28) && p_h.page_count <= (1u << 24) && p_h.lod_count <= MESH_MAX_LODS && p_h.section_count <= 16;
}

static std::vector<uint8_t> _read_range(std::ifstream& r_file, uint64_t p_offset, uint64_t p_size)
{
    std::vector<uint8_t> bytes((size_t)p_size);
    r_file.clear();
    r_file.seekg((std::streamoff)p_offset);
    if (p_size && !r_file.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize)p_size)) bytes.clear();
    return bytes;
}

static const char* _open_streamed(std::ifstream& r_file, uint64_t p_file_size, MeshData& r_data)
{
    const std::vector<uint8_t> head = _read_range(r_file, 0, std::min<uint64_t>(p_file_size, sizeof(AssetHeader) + sizeof(MeshPayloadHeader) + sizeof(MeshRigHeader)));
    size_t at = sizeof(AssetHeader);
    MeshPayloadHeader& h = r_data.header;
    if (!_read(head, at, &h, 1)) return "truncated header";
    if (!_counts_sane(h)) return "counts out of range";

    if (r_data.skinned()) {
        MeshRigHeader rh{};
        if (!_read(head, at, &rh, 1) || rh.joint_count > MESH_MAX_JOINTS) return "bad rig";
        const std::vector<uint8_t> rig = _read_range(r_file, at - sizeof(rh), mesh_rig_bytes(rh));
        if (rig.empty() || !mesh_parse_rig(rig.data(), rig.size(), r_data.rig)) return "bad rig";
        at = at - sizeof(rh) + rig.size();
    }

    const std::vector<uint8_t> table = _read_range(r_file, at, (uint64_t)h.section_count * sizeof(MeshSection));
    r_data.sections.resize(h.section_count);
    size_t t = 0;
    if (!_read(table, t, r_data.sections.data(), h.section_count)) return "truncated section table";

    const MeshSection* resident = nullptr;
    const MeshSection* joint_boxes = nullptr;
    const MeshSection* sdf_section = nullptr;
    for (const MeshSection& s : r_data.sections) {
        if (s.offset + s.size > p_file_size || s.offset + s.size < s.offset) return "section out of bounds";
        if (s.type == MeshSectionType::RASTER_RESIDENT) resident = &s;
        if (s.type == MeshSectionType::JOINT_BOXES) joint_boxes = &s;
        if (s.type == MeshSectionType::SDF) sdf_section = &s;
    }
    if (!resident) return "no raster section";
    if (sdf_section && sdf_section->size) {
        if (sdf_section->size % sizeof(uint32_t)) return "bad sdf";
        const std::vector<uint8_t> words = _read_range(r_file, sdf_section->offset, sdf_section->size);
        if (words.size() != sdf_section->size) return "truncated sdf";
        r_data.sdf.resize(words.size() / sizeof(uint32_t));
        std::memcpy(r_data.sdf.data(), words.data(), words.size());
        if (const char* why = mesh_validate_sdf(r_data.sdf)) return why;
    }
    if (joint_boxes && joint_boxes->size) {
        if (joint_boxes->size % sizeof(MeshJointBox) || joint_boxes->size / sizeof(MeshJointBox) > MESH_MAX_JOINTS) return "bad joint boxes";
        const std::vector<uint8_t> boxes = _read_range(r_file, joint_boxes->offset, joint_boxes->size);
        if (boxes.size() != joint_boxes->size) return "truncated joint boxes";
        r_data.joint_boxes.resize(boxes.size() / sizeof(MeshJointBox));
        std::memcpy(r_data.joint_boxes.data(), boxes.data(), boxes.size());
    }

    const std::vector<uint8_t> block = _read_range(r_file, resident->offset, resident->size);
    if (block.size() != resident->size) return "truncated raster section";
    size_t b = 0;
    r_data.lods.resize(h.lod_count);
    r_data.pages.resize(h.page_count);
    r_data.meshlets.resize(h.meshlet_count);
    const bool ok = _read(block, b, r_data.lods.data(), r_data.lods.size())
        && _read(block, b, r_data.pages.data(), r_data.pages.size())
        && _read(block, b, r_data.meshlets.data(), r_data.meshlets.size());
    if (!ok) return "truncated raster section";

    for (const MeshPage& page : r_data.pages) {
        if (page.offset + page.size > p_file_size) return "page out of bounds";
        if ((uint64_t)page.tri_bytes + page.vertex_bytes + page.skin_bytes > page.size) return "page streams out of bounds";
    }
    return mesh_validate_tables(r_data);
}

const char* mesh_decode_page(const uint8_t* p_blob, size_t p_size, const MeshPage& p_page, uint32_t p_flags, MeshPageData& r_out)
{
    const bool skinned = has_flag((MeshFlags)p_flags, MeshFlags::SKINNED);
    const bool wide = has_flag((MeshFlags)p_flags, MeshFlags::WIDE_SLOTS);
    if (p_size != p_page.size) return "page size mismatch";
    const uint64_t used = (uint64_t)p_page.tri_bytes + p_page.vertex_bytes + p_page.skin_bytes;
    if (used > p_size) return "page streams out of bounds";
    const size_t slot_bytes = p_size - (size_t)used;
    if ((!skinned && p_page.skin_bytes) || (!wide && slot_bytes)) return "unexpected page stream";

    const uint8_t* p = p_blob;
    if (!_decode(p, p_page.tri_bytes, p_page.tri_count, r_out.tris)) return "bad triangle stream";
    p += p_page.tri_bytes;
    if (!_decode(p, p_page.vertex_bytes, p_page.vertex_count, r_out.vertices)) return "bad vertex stream";
    p += p_page.vertex_bytes;
    if (skinned) {
        if (!_decode(p, p_page.skin_bytes, p_page.vertex_count, r_out.skin)) return "bad skin stream";
        p += p_page.skin_bytes;
    } else {
        r_out.skin.clear();
    }
    if (wide) {
        if (!_decode(p, slot_bytes, p_page.tri_count, r_out.tri_slots)) return "bad slot stream";
    } else {
        r_out.tri_slots.clear();
    }
    return nullptr;
}

bool mesh_open(const std::filesystem::path& p_bin, MeshData& r_tables, uint32_t& r_version, std::string& r_error)
{
    r_tables = {};
    r_version = 0;
    std::ifstream f(p_bin, std::ios::binary | std::ios::ate);
    if (!f) { r_error = "cannot open"; return false; }
    const uint64_t file_size = (uint64_t)f.tellg();
    AssetHeader ah{};
    f.seekg(0);
    if (file_size < sizeof(ah) || !f.read(reinterpret_cast<char*>(&ah), sizeof(ah))) { r_error = "too small"; return false; }
    if (ah.magic != BCON_MAGIC || ah.type != AssetType::MESH) { r_error = "bad asset header"; return false; }
    if (!asset_version_supported(AssetType::MESH, ah.version)) { r_error = "unsupported mesh version"; return false; }
    r_version = ah.version;
    if (const char* why = _open_streamed(f, file_size, r_tables)) {
        r_error = why;
        r_tables = {};
        return false;
    }
    return true;
}

bool mesh_load(const std::filesystem::path& p_bin, MeshData& r_data, std::string& r_error)
{
    r_data = {};
    std::ifstream f(p_bin, std::ios::binary | std::ios::ate);
    if (!f) { r_error = "cannot open"; return false; }
    const uint64_t file_size = (uint64_t)f.tellg();
    AssetHeader ah{};
    f.seekg(0);
    if (file_size < sizeof(ah) || !f.read(reinterpret_cast<char*>(&ah), sizeof(ah))) { r_error = "too small"; return false; }
    if (ah.magic != BCON_MAGIC || ah.type != AssetType::MESH) { r_error = "bad asset header"; return false; }
    if (!asset_version_supported(AssetType::MESH, ah.version)) { r_error = "unsupported mesh version"; return false; }
    if ((uint64_t)ah.payload_size + sizeof(ah) > file_size) { r_error = "truncated payload"; return false; }

    const char* why = _open_streamed(f, file_size, r_data);
    {
        if (!why) {
            const MeshPayloadHeader& h = r_data.header;
            r_data.local_tris.resize(h.tri_count);
            r_data.vertices.resize(h.vertex_count);
            r_data.skin.resize(r_data.skinned() ? h.vertex_count : 0u);
            r_data.tri_slots.resize(r_data.wide_slots() ? h.tri_count : 0u);
            MeshPageData page;
            for (uint32_t i = 0; i < h.page_count && !why; i++) {
                const MeshPage& info = r_data.pages[i];
                const std::vector<uint8_t> blob = _read_range(f, info.offset, info.size);
                if (blob.size() != info.size) { why = "truncated page"; break; }
                why = mesh_decode_page(blob.data(), blob.size(), info, h.flags, page);
                if (why) break;
                std::copy(page.tris.begin(), page.tris.end(), r_data.local_tris.begin() + info.tri_first);
                std::copy(page.vertices.begin(), page.vertices.end(), r_data.vertices.begin() + info.vertex_first);
                if (r_data.skinned()) std::copy(page.skin.begin(), page.skin.end(), r_data.skin.begin() + info.vertex_first);
                if (r_data.wide_slots()) std::copy(page.tri_slots.begin(), page.tri_slots.end(), r_data.tri_slots.begin() + info.tri_first);
            }
            if (!why) why = mesh_validate(r_data);
        }
    }
    if (why) {
        r_error = why;
        r_data = {};
        return false;
    }
    return true;
}

bool mesh_read_stats(const std::filesystem::path& p_bin, MeshStats& r_stats)
{
    r_stats = {};
    std::error_code ec;
    r_stats.disk_size = std::filesystem::file_size(p_bin, ec);
    if (ec) return false;

    std::ifstream f(p_bin, std::ios::binary);
    AssetHeader ah{};
    if (!f.read(reinterpret_cast<char*>(&ah), sizeof(ah))) return false;
    if (ah.magic != BCON_MAGIC || ah.type != AssetType::MESH) return false;

    {
        MeshPayloadHeader h{};
        if (!f.read(reinterpret_cast<char*>(&h), sizeof(h))) return false;
        if (has_flag((MeshFlags)h.flags, MeshFlags::SKINNED)) {
            MeshRigHeader rh{};
            if (f.read(reinterpret_cast<char*>(&rh), sizeof(rh))) r_stats.joints = rh.joint_count;
        }
        r_stats.vertices = h.source_vertex_count;
        r_stats.triangles = h.lod0_tri_count;
        r_stats.slots = h.slot_count;
        r_stats.meshlets = h.meshlet_count;
        r_stats.meshlet_vertices = h.vertex_count;
        r_stats.meshlet_triangles = h.tri_count;
        r_stats.lods = h.lod_count;
        r_stats.size = h.pos_extent;
        r_stats.bounds_min = h.pos_min;
        return true;
    }
}

size_t mesh_rig_bytes(const MeshRigHeader& p_header)
{
    return sizeof(MeshRigHeader) + (size_t)p_header.joint_count * sizeof(mat4) + p_header.name_bytes;
}

static bool _seek_rig(std::fstream& r_file)
{
    AssetHeader ah{};
    if (!r_file.read(reinterpret_cast<char*>(&ah), sizeof(ah))) return false;
    if (ah.magic != BCON_MAGIC || ah.type != AssetType::MESH || ah.version != MESH_VERSION) return false;
    MeshPayloadHeader header{};
    if (!r_file.read(reinterpret_cast<char*>(&header), sizeof(header))) return false;
    return has_flag((MeshFlags)header.flags, MeshFlags::SKINNED);
}

bool mesh_parse_rig(const uint8_t* p_data, size_t p_size, MeshRig& r_rig)
{
    r_rig = {};
    MeshRigHeader rh{};
    if (p_size < sizeof(rh)) return false;
    std::memcpy(&rh, p_data, sizeof(rh));
    if (rh.joint_count > MESH_MAX_JOINTS || p_size < mesh_rig_bytes(rh)) return false;

    const uint8_t* binds = p_data + sizeof(rh);
    const char* text = reinterpret_cast<const char*>(binds + (size_t)rh.joint_count * sizeof(mat4));
    r_rig.skeleton = rh.skeleton;
    r_rig.inverse_binds.resize(rh.joint_count);
    if (rh.joint_count) std::memcpy(r_rig.inverse_binds.data(), binds, (size_t)rh.joint_count * sizeof(mat4));

    size_t at = 0;
    r_rig.joints.resize(rh.joint_count);
    for (uint32_t i = 0; i < rh.joint_count; ++i) {
        const size_t len = strnlen(text + at, rh.name_bytes - at);
        if (at + len >= rh.name_bytes) return false;
        r_rig.joints[i].assign(text + at, len);
        at += len + 1;
    }
    return true;
}

bool mesh_read_rig(const std::filesystem::path& p_bin, MeshRig& r_rig)
{
    r_rig = {};
    std::fstream f(p_bin, std::ios::in | std::ios::binary);
    MeshRigHeader rh{};
    if (!_seek_rig(f) || !f.read(reinterpret_cast<char*>(&rh), sizeof(rh)) || rh.joint_count > MESH_MAX_JOINTS) return false;

    std::vector<uint8_t> block(mesh_rig_bytes(rh));
    std::memcpy(block.data(), &rh, sizeof(rh));
    if (!f.read(reinterpret_cast<char*>(block.data() + sizeof(rh)), (std::streamsize)(block.size() - sizeof(rh)))) return false;
    f.close();
    if (!mesh_parse_rig(block.data(), block.size(), r_rig)) return false;
    return true;
}

static bool _section_table(std::ifstream& r_file, uint64_t p_file_size, uint64_t& r_table_at, MeshPayloadHeader& r_header)
{
    const std::vector<uint8_t> head = _read_range(r_file, 0, std::min<uint64_t>(p_file_size, sizeof(AssetHeader) + sizeof(MeshPayloadHeader) + sizeof(MeshRigHeader)));
    if (head.size() < sizeof(AssetHeader) + sizeof(MeshPayloadHeader)) return false;
    AssetHeader ah;
    std::memcpy(&ah, head.data(), sizeof(ah));
    if (ah.magic != BCON_MAGIC || ah.type != AssetType::MESH || ah.version != MESH_VERSION) return false;
    std::memcpy(&r_header, head.data() + sizeof(ah), sizeof(r_header));
    if (r_header.section_count > 16) return false;
    uint64_t at = sizeof(AssetHeader) + sizeof(MeshPayloadHeader);
    if (r_header.flags & (uint32_t)MeshFlags::SKINNED) {
        if (head.size() < at + sizeof(MeshRigHeader)) return false;
        MeshRigHeader rh;
        std::memcpy(&rh, head.data() + at, sizeof(rh));
        if (rh.joint_count > MESH_MAX_JOINTS) return false;
        at += mesh_rig_bytes(rh);
    }
    if (at + (uint64_t)r_header.section_count * sizeof(MeshSection) > p_file_size) return false;
    r_table_at = at;
    return true;
}

static int _section_entry(std::ifstream& r_file, uint64_t p_file_size, MeshSectionType p_type, uint64_t& r_table_at, MeshSection& r_section, std::vector<MeshSection>* r_all = nullptr)
{
    MeshPayloadHeader h{};
    if (!_section_table(r_file, p_file_size, r_table_at, h)) return -1;
    const std::vector<uint8_t> table = _read_range(r_file, r_table_at, (uint64_t)h.section_count * sizeof(MeshSection));
    if (table.size() != (size_t)h.section_count * sizeof(MeshSection)) return -1;
    if (r_all) {
        r_all->resize(h.section_count);
        if (h.section_count) std::memcpy(r_all->data(), table.data(), table.size());
    }
    int found = -1;
    for (uint32_t i = 0; i < h.section_count && found < 0; i++) {
        std::memcpy(&r_section, table.data() + (size_t)i * sizeof(MeshSection), sizeof(MeshSection));
        if (r_section.type == p_type) found = (int)i;
    }
    return found;
}

static int _collision_entry(std::ifstream& r_file, uint64_t p_file_size, uint64_t& r_table_at, MeshSection& r_section)
{
    return _section_entry(r_file, p_file_size, MeshSectionType::COLLISION, r_table_at, r_section);
}

bool mesh_read_collision(const std::filesystem::path& p_bin, std::vector<uint8_t>& r_collision)
{
    r_collision.clear();
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(p_bin, ec);
    if (ec) return false;
    std::ifstream f(p_bin, std::ios::binary);
    if (!f) return false;
    uint64_t table_at = 0;
    MeshSection section{};
    if (_collision_entry(f, size, table_at, section) < 0 || section.size == 0 || section.offset + section.size > size) return false;
    r_collision = _read_range(f, section.offset, section.size);
    return r_collision.size() == section.size;
}

bool mesh_has_collision_slot(const std::filesystem::path& p_bin)
{
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(p_bin, ec);
    if (ec) return false;
    std::ifstream f(p_bin, std::ios::binary);
    if (!f) return false;
    uint64_t table_at = 0;
    MeshSection section{};
    return _collision_entry(f, size, table_at, section) >= 0;
}

MeshCollisionWrite mesh_write_collision(const std::filesystem::path& p_src, const std::filesystem::path& p_dst, const std::vector<uint8_t>& p_collision)
{
    using enum MeshCollisionWrite;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(p_src, ec);
    if (ec) return FAILED;
    std::ifstream f(p_src, std::ios::binary);
    if (!f) return FAILED;
    uint64_t table_at = 0;
    MeshSection section{};
    const int index = _collision_entry(f, size, table_at, section);
    if (index < 0) return NO_SLOT;
    if (section.offset + section.size != size) return FAILED;

    std::vector<uint8_t> bytes = _read_range(f, 0, section.offset);
    f.close();
    if (bytes.size() != section.offset) return FAILED;
    if (bytes.size() + p_collision.size() > UINT32_MAX) return FAILED;
    bytes.insert(bytes.end(), p_collision.begin(), p_collision.end());

    section.size = p_collision.size();
    std::memcpy(bytes.data() + table_at + (size_t)index * sizeof(MeshSection), &section, sizeof(section));
    AssetHeader ah;
    std::memcpy(&ah, bytes.data(), sizeof(ah));
    ah.payload_size = (uint32_t)(bytes.size() - sizeof(AssetHeader));
    std::memcpy(bytes.data(), &ah, sizeof(ah));

    std::filesystem::create_directories(p_dst.parent_path(), ec);
    return write_file_atomic(p_dst, bytes.data(), bytes.size()) ? OK : FAILED;
}

bool mesh_read_section(const std::filesystem::path& p_bin, MeshSectionType p_type, std::vector<uint8_t>& r_bytes, Guid* r_guid)
{
    r_bytes.clear();
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(p_bin, ec);
    if (ec) return false;
    std::ifstream f(p_bin, std::ios::binary);
    if (!f) return false;
    uint64_t table_at = 0;
    MeshSection section{};
    if (_section_entry(f, size, p_type, table_at, section) < 0 || section.size == 0 || section.offset + section.size > size) return false;
    if (r_guid) {
        const std::vector<uint8_t> head = _read_range(f, 0, sizeof(AssetHeader));
        if (head.size() != sizeof(AssetHeader)) return false;
        AssetHeader ah;
        std::memcpy(&ah, head.data(), sizeof(ah));
        *r_guid = ah.guid;
    }
    r_bytes = _read_range(f, section.offset, section.size);
    return r_bytes.size() == section.size;
}

bool mesh_replace_section(const std::filesystem::path& p_bin, MeshSectionType p_type, const std::vector<uint8_t>& p_bytes)
{
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(p_bin, ec);
    if (ec) return false;
    std::ifstream f(p_bin, std::ios::binary);
    if (!f) return false;
    uint64_t table_at = 0;
    MeshSection target{};
    std::vector<MeshSection> all;
    const int index = _section_entry(f, size, p_type, table_at, target, &all);
    if (index < 0 || target.offset + target.size > size) return false;

    uint64_t span_end = size;
    for (size_t i = (size_t)index + 1; i < all.size(); i++) {
        const MeshSection& s = all[i];
        if (s.offset < target.offset) return false;
        if (s.type == MeshSectionType::RASTER_RESIDENT || s.type == MeshSectionType::RASTER_PAGES) return false;
        span_end = std::min(span_end, s.offset);
    }
    if (span_end < target.offset + target.size) return false;

    std::vector<uint8_t> bytes = _read_range(f, 0, size);
    f.close();
    if (bytes.size() != size) return false;
    const int64_t delta = (int64_t)p_bytes.size() - (int64_t)(span_end - target.offset);
    if ((int64_t)size + delta > (int64_t)UINT32_MAX) return false;

    std::vector<uint8_t> out;
    out.reserve((size_t)((int64_t)size + delta));
    out.insert(out.end(), bytes.begin(), bytes.begin() + (ptrdiff_t)target.offset);
    out.insert(out.end(), p_bytes.begin(), p_bytes.end());
    out.insert(out.end(), bytes.begin() + (ptrdiff_t)span_end, bytes.end());

    for (size_t i = 0; i < all.size(); i++) {
        MeshSection s = all[i];
        if ((int)i == index) s.size = p_bytes.size();
        else if ((int)i > index) s.offset = (uint64_t)((int64_t)s.offset + delta);
        std::memcpy(out.data() + table_at + i * sizeof(MeshSection), &s, sizeof(s));
    }
    AssetHeader ah;
    std::memcpy(&ah, out.data(), sizeof(ah));
    ah.payload_size = (uint32_t)(out.size() - sizeof(AssetHeader));
    std::memcpy(out.data(), &ah, sizeof(ah));
    return write_file_atomic(p_bin, out.data(), out.size());
}

bool mesh_read_materials(const std::filesystem::path& p_bin, std::vector<Guid>& r_materials, Guid* r_guid)
{
    r_materials.clear();
    std::vector<uint8_t> bytes;
    if (!mesh_read_section(p_bin, MeshSectionType::MATERIALS, bytes, r_guid) || bytes.size() % sizeof(Guid)) return false;
    r_materials.resize(bytes.size() / sizeof(Guid));
    std::memcpy(r_materials.data(), bytes.data(), bytes.size());
    return true;
}

bool mesh_write_materials(const std::filesystem::path& p_bin, const std::vector<Guid>& p_materials)
{
    std::vector<Guid> current;
    mesh_read_materials(p_bin, current);
    if (current == p_materials) return true;
    std::vector<uint8_t> bytes(p_materials.size() * sizeof(Guid));
    if (!bytes.empty()) std::memcpy(bytes.data(), p_materials.data(), bytes.size());
    return mesh_replace_section(p_bin, MeshSectionType::MATERIALS, bytes);
}

bool mesh_asset_materials(const std::filesystem::path& p_mesh_asset, Guid& r_guid, std::vector<Guid>& r_materials)
{
    r_materials.clear();
    toml::table tbl;
    try { tbl = toml::parse_file(p_mesh_asset.string()); }
    catch (const toml::parse_error&) { return false; }
    if (asset_type_from_u32((uint32_t)tbl["asset"]["type"].value_or<int64_t>(0)) != AssetType::MESH) return false;
    r_guid = Guid::from_string(tbl["asset"]["guid"].value_or(std::string{}));
    if (const toml::array* arr = tbl[asset_type_section(AssetType::MESH)]["materials"].as_array()) {
        for (const toml::node& n : *arr) r_materials.push_back(Guid::from_string(n.value_or(std::string{})));
    }
    return r_guid.valid();
}

bool mesh_save_asset_materials(const std::filesystem::path& p_mesh_asset, const std::vector<Guid>& p_materials)
{
    toml::table tbl;
    try { tbl = toml::parse_file(p_mesh_asset.string()); }
    catch (const toml::parse_error&) { return false; }
    toml::table* mesh = tbl[asset_type_section(AssetType::MESH)].as_table();
    if (!mesh) {
        tbl.insert_or_assign(std::string(asset_type_section(AssetType::MESH)), toml::table{});
        mesh = tbl[asset_type_section(AssetType::MESH)].as_table();
    }
    toml::array slots;
    for (Guid m : p_materials) slots.push_back(m.valid() ? m.to_string() : std::string{});
    mesh->insert_or_assign("materials", std::move(slots));
    std::ostringstream ss;
    ss << tbl;
    return write_file_atomic(p_mesh_asset, ss.str());
}

const char* collision_type_name(CollisionType p_type)
{
    switch (p_type) {
        case CollisionType::MESH: return "mesh";
        case CollisionType::HULL: return "hull";
        case CollisionType::BOX: return "box";
        case CollisionType::SPHERE: return "sphere";
        case CollisionType::CAPSULE: return "capsule";
        case CollisionType::SHAPES: return "shapes";
        case CollisionType::CYLINDER: return "cylinder";
        case CollisionType::TAPERED_CYLINDER: return "tapered_cylinder";
        case CollisionType::TAPERED_CAPSULE: return "tapered_capsule";
        case CollisionType::WEDGE: return "wedge";
        case CollisionType::NONE: return "none";
        default: return "mesh";
    }
}

const char* collision_type_label(CollisionType p_type)
{
    switch (p_type) {
        case CollisionType::MESH: return "Triangle Mesh";
        case CollisionType::HULL: return "Convex Hull";
        case CollisionType::BOX: return "Box";
        case CollisionType::SPHERE: return "Sphere";
        case CollisionType::CAPSULE: return "Capsule";
        case CollisionType::SHAPES: return "Shapes";
        case CollisionType::CYLINDER: return "Cylinder";
        case CollisionType::TAPERED_CYLINDER: return "Tapered Cylinder";
        case CollisionType::TAPERED_CAPSULE: return "Tapered Capsule";
        case CollisionType::WEDGE: return "Wedge";
        case CollisionType::NONE: return "None";
        default: return "Triangle Mesh";
    }
}

bool collision_type_shape(CollisionType p_type)
{
    switch (p_type) {
        case CollisionType::BOX:
        case CollisionType::SPHERE:
        case CollisionType::CAPSULE:
        case CollisionType::CYLINDER:
        case CollisionType::TAPERED_CYLINDER:
        case CollisionType::TAPERED_CAPSULE:
        case CollisionType::WEDGE:
            return true;
        default:
            return false;
    }
}

CollisionType collision_type_from_name(const std::string& p_name, CollisionType p_fallback)
{
    for (uint32_t i = 0; i < (uint32_t)CollisionType::COUNT; i++) {
        if (p_name == collision_type_name((CollisionType)i)) return (CollisionType)i;
    }
    return p_fallback;
}

bool Collision::has_triangle_mesh() const
{
    if (type == CollisionType::MESH) return true;
    for (const CollisionPart& part : parts) {
        if (part.kind() == CollisionType::MESH) return true;
    }
    return false;
}

Error Collision::from_payload(const uint8_t* p_data, size_t p_size)
{
    using enum Error;
    if (!p_data || p_size < sizeof(CollisionPayloadHeader)) return FAILED;

    CollisionPayloadHeader ph;
    std::memcpy(&ph, p_data, sizeof(ph));
    const size_t vertex_bytes = (size_t)ph.vertex_count * sizeof(vec3);
    const size_t index_bytes = (size_t)ph.triangle_count * 3 * sizeof(uint32_t);
    if (ph.type >= (uint32_t)CollisionType::COUNT) return FAILED;
    size_t shape_bytes = 0;
    uint32_t shape_count = 0;
    size_t part_bytes = 0;
    uint32_t part_count = 0;
    const size_t base = sizeof(ph) + vertex_bytes + index_bytes;
    if (ph.type == (uint32_t)CollisionType::SHAPES) {
        if (p_size < base + sizeof(uint32_t)) return FAILED;
        std::memcpy(&shape_count, p_data + base, sizeof(uint32_t));
        if (shape_count > (1u << 16)) return FAILED;
        shape_bytes = sizeof(uint32_t) + (size_t)shape_count * sizeof(CollisionShape);
        if (p_size >= base + shape_bytes + sizeof(uint32_t)) {
            std::memcpy(&part_count, p_data + base + shape_bytes, sizeof(uint32_t));
            if (part_count > (1u << 16)) return FAILED;
            part_bytes = sizeof(uint32_t) + (size_t)part_count * sizeof(CollisionPart);
        }
    }
    if (p_size != base + shape_bytes + part_bytes) return FAILED;

    const Guid keep = guid;
    *this = Collision{};
    guid = keep;
    type = (CollisionType)ph.type;
    source_triangles = ph.source_triangle_count;
    bounds_min = vec3(ph.bounds_min);
    bounds_max = vec3(ph.bounds_max);
    center = vec3(ph.center);
    radius = ph.center.w;
    rotation = quat(ph.rotation.w, ph.rotation.x, ph.rotation.y, ph.rotation.z);
    half_extents = vec3(ph.half_extents);
    half_height = ph.half_extents.w;
    vertices.resize(ph.vertex_count);
    indices.resize((size_t)ph.triangle_count * 3);
    const uint8_t* p = p_data + sizeof(ph);
    if (vertex_bytes) std::memcpy(vertices.data(), p, vertex_bytes);
    if (index_bytes) std::memcpy(indices.data(), p + vertex_bytes, index_bytes);
    for (uint32_t i : indices) {
        if (i >= ph.vertex_count) return FAILED;
    }
    shapes.resize(shape_count);
    if (shape_count) std::memcpy(shapes.data(), p_data + base + sizeof(uint32_t), (size_t)shape_count * sizeof(CollisionShape));
    for (const CollisionShape& shape : shapes) {
        if (!collision_type_shape(shape.kind())) return FAILED;
    }
    parts.resize(part_count);
    if (part_count) std::memcpy(parts.data(), p_data + base + shape_bytes + sizeof(uint32_t), (size_t)part_count * sizeof(CollisionPart));
    for (const CollisionPart& part : parts) {
        if (part.kind() != CollisionType::MESH && part.kind() != CollisionType::HULL) return FAILED;
        if ((uint64_t)part.vertex_first + part.vertex_count > vertices.size() || (uint64_t)part.index_first + part.index_count > indices.size()) return FAILED;
        for (uint32_t i = part.index_first; i < part.index_first + part.index_count; i++) {
            if (indices[i] < part.vertex_first || indices[i] >= part.vertex_first + part.vertex_count) return FAILED;
        }
    }
    return OK;
}

std::vector<uint8_t> Collision::to_payload() const
{
    CollisionPayloadHeader ph{};
    ph.type = (uint32_t)type;
    ph.vertex_count = (uint32_t)vertices.size();
    ph.triangle_count = triangle_count();
    ph.source_triangle_count = source_triangles;
    ph.bounds_min = vec4(bounds_min, 0.0f);
    ph.bounds_max = vec4(bounds_max, 0.0f);
    ph.center = vec4(center, radius);
    ph.rotation = vec4(rotation.x, rotation.y, rotation.z, rotation.w);
    ph.half_extents = vec4(half_extents, half_height);

    const size_t vertex_bytes = vertices.size() * sizeof(vec3);
    const size_t index_bytes = (size_t)ph.triangle_count * 3 * sizeof(uint32_t);
    const size_t base = sizeof(ph) + vertex_bytes + index_bytes;
    const bool has_shapes = type == CollisionType::SHAPES;
    const uint32_t shape_count = has_shapes ? (uint32_t)shapes.size() : 0u;
    const uint32_t part_count = has_shapes ? (uint32_t)parts.size() : 0u;
    const size_t shape_bytes = has_shapes ? sizeof(uint32_t) + (size_t)shape_count * sizeof(CollisionShape) : 0;
    const size_t part_bytes = part_count ? sizeof(uint32_t) + (size_t)part_count * sizeof(CollisionPart) : 0;
    std::vector<uint8_t> payload(base + shape_bytes + part_bytes);
    std::memcpy(payload.data(), &ph, sizeof(ph));
    if (vertex_bytes) std::memcpy(payload.data() + sizeof(ph), vertices.data(), vertex_bytes);
    if (index_bytes) std::memcpy(payload.data() + sizeof(ph) + vertex_bytes, indices.data(), index_bytes);
    if (has_shapes) {
        std::memcpy(payload.data() + base, &shape_count, sizeof(uint32_t));
        if (shape_count) std::memcpy(payload.data() + base + sizeof(uint32_t), shapes.data(), (size_t)shape_count * sizeof(CollisionShape));
    }
    if (part_count) {
        uint8_t* p = payload.data() + base + shape_bytes;
        std::memcpy(p, &part_count, sizeof(uint32_t));
        std::memcpy(p + sizeof(uint32_t), parts.data(), (size_t)part_count * sizeof(CollisionPart));
    }
    return payload;
}

mat4 JointTransform::matrix() const
{
    return translate(mat4(1.0f), translation) * mat4_cast(rotation) * glm::scale(mat4(1.0f), scale);
}

int32_t Skeleton::find(std::string_view p_name) const
{
    for (size_t i = 0; i < names.size(); ++i) {
        if (names[i] == p_name) return (int32_t)i;
    }
    return SKELETON_NO_JOINT;
}

uint64_t Skeleton::fingerprint() const
{
    uint64_t h = HASH_FNV_OFFSET;
    for (size_t i = 0; i < names.size(); ++i) {
        h = hash_fnv(names[i], h);
        h = hash_fnv_step(h, (uint64_t)(int64_t)parents[i]);
    }
    return h;
}

void Skeleton::globals(const JointTransform* p_local, mat4* r_global) const
{
    for (size_t i = 0; i < names.size(); ++i) {
        const mat4 local = p_local[i].matrix();
        r_global[i] = parents[i] == SKELETON_NO_JOINT ? local : r_global[parents[i]] * local;
    }
}

Error Skeleton::load_cooked(const std::filesystem::path& p_path)
{
    std::vector<uint8_t> payload;
    Guid owner;
    if (!mesh_read_section(p_path, MeshSectionType::SKELETON, payload, &owner) || decode(payload) != Error::OK) return Error::FAILED;
    guid = owner;
    return Error::OK;
}

Error Skeleton::save_cooked(const std::filesystem::path& p_path) const
{
    std::vector<uint8_t> payload;
    if (encode(payload) != Error::OK) return Error::FAILED;
    return mesh_replace_section(p_path, MeshSectionType::SKELETON, payload) ? Error::OK : Error::FAILED;
}

Error Skeleton::decode(const std::vector<uint8_t>& payload)
{
    using enum Error;
    if (payload.size() < sizeof(SkeletonPayloadHeader)) return FAILED;

    SkeletonPayloadHeader ph;
    std::memcpy(&ph, payload.data(), sizeof(ph));
    const size_t parent_bytes = (size_t)ph.joint_count * sizeof(int32_t);
    const size_t rest_bytes = (size_t)ph.joint_count * sizeof(JointTransform);
    const size_t base_bytes = sizeof(ph) + parent_bytes + rest_bytes + ph.name_bytes;
    if (ph.joint_count > SKELETON_MAX_JOINTS || payload.size() < base_bytes) return FAILED;

    const uint8_t* p = payload.data() + sizeof(ph);
    *this = Skeleton{};
    parents.resize(ph.joint_count);
    rest.resize(ph.joint_count);
    if (ph.joint_count) {
        std::memcpy(parents.data(), p, parent_bytes);
        std::memcpy(rest.data(), p + parent_bytes, rest_bytes);
    }

    const char* text = reinterpret_cast<const char*>(p + parent_bytes + rest_bytes);
    size_t at = 0;
    names.resize(ph.joint_count);
    for (uint32_t i = 0; i < ph.joint_count; ++i) {
        const size_t len = strnlen(text + at, ph.name_bytes - at);
        if (at + len >= ph.name_bytes) return FAILED;
        names[i].assign(text + at, len);
        at += len + 1;
        if (parents[i] >= (int32_t)i) return FAILED;
    }

    if (payload.size() != base_bytes) return FAILED;
    return OK;
}

Error Skeleton::encode(std::vector<uint8_t>& r_payload) const
{
    using enum Error;
    const uint32_t count = joint_count();
    if (count > SKELETON_MAX_JOINTS || parents.size() != count || rest.size() != count) return FAILED;

    std::string text;
    for (const std::string& n : names) {
        text.append(n);
        text.push_back('\0');
    }

    const SkeletonPayloadHeader ph{ fingerprint(), count, (uint32_t)text.size() };
    const size_t parent_bytes = (size_t)count * sizeof(int32_t);
    const size_t rest_bytes = (size_t)count * sizeof(JointTransform);
    const size_t base_bytes = sizeof(ph) + parent_bytes + rest_bytes + text.size();
    std::vector<uint8_t>& payload = r_payload;
    payload.assign(base_bytes, 0);
    uint8_t* p = payload.data();
    std::memcpy(p, &ph, sizeof(ph));
    if (count) {
        std::memcpy(p + sizeof(ph), parents.data(), parent_bytes);
        std::memcpy(p + sizeof(ph) + parent_bytes, rest.data(), rest_bytes);
    }
    if (!text.empty()) std::memcpy(p + sizeof(ph) + parent_bytes + rest_bytes, text.data(), text.size());
    return OK;
}

}
