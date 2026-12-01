#include <core/assets/lmesh.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <deque>

namespace lumen {

static constexpr uint32_t SDF_TRI_NONE = 0xFFFFFFFFu;
static constexpr float SDF_BAND_VOXELS = 3.0f;
static constexpr float SDF_NEAR_VOXELS = 0.87f;
static constexpr uint32_t SDF_SWEEPS = 2;

static vec3 _closest_on_triangle(const vec3& p, const vec3& a, const vec3& b, const vec3& c)
{
    const vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    const vec3 bp = p - b;
    const float d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    const vec3 cp = p - c;
    const float d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

const char* lmesh_sdf_build(const LMeshSource& p_src, LMeshSdf& r_sdf)
{
    r_sdf = {};
    if (!p_src.skin.empty() || p_src.indices.size() < 3) return nullptr;

    std::vector<uint32_t> tris;
    for (const Cluster& c : p_src.clusters) {
        if (c.self_group != CLUSTER_GROUP_NONE) continue;
        for (uint32_t i = 0; i + 2 < c.index_count; i += 3) tris.push_back((c.index_base + i) / 3);
    }
    if (tris.empty()) {
        for (uint32_t t = 0; t < (uint32_t)p_src.indices.size() / 3; t++) tris.push_back(t);
    }

    std::vector<vec3> positions(p_src.positions.size());
    for (size_t v = 0; v < positions.size(); v++) positions[v] = p_src.pos_min + vec3(p_src.positions[v].position) / 65535.0f * p_src.pos_extent;

    const vec3 extent = glm::max(p_src.pos_extent, vec3(1e-4f));
    const float longest = std::max(extent.x, std::max(extent.y, extent.z));
    if (longest <= 1e-4f) return nullptr;
    float voxel = longest / (float)LMESH_SDF_TARGET_RES;
    uvec3 dims;
    for (int i = 0; i < 3; i++) dims[i] = (uint32_t)std::ceil(extent[i] / voxel) + 1 + 2 * LMESH_SDF_PAD;
    if (std::max(dims.x, std::max(dims.y, dims.z)) > LMESH_SDF_MAX_RES) {
        voxel = longest / (float)(LMESH_SDF_MAX_RES - 1 - 2 * LMESH_SDF_PAD);
        for (int i = 0; i < 3; i++) dims[i] = std::min((uint32_t)std::ceil(extent[i] / voxel) + 1 + 2 * LMESH_SDF_PAD, LMESH_SDF_MAX_RES);
    }
    const vec3 origin = p_src.pos_min - vec3((float)LMESH_SDF_PAD * voxel);
    const size_t count = (size_t)dims.x * dims.y * dims.z;
    auto index = [&](uint32_t x, uint32_t y, uint32_t z) { return ((size_t)z * dims.y + y) * dims.x + x; };
    auto point = [&](uint32_t x, uint32_t y, uint32_t z) { return origin + vec3((float)x, (float)y, (float)z) * voxel; };

    std::vector<float> best(count, FLT_MAX);
    std::vector<uint32_t> owner(count, SDF_TRI_NONE);
    const float band = SDF_BAND_VOXELS * voxel;
    for (uint32_t t : tris) {
        const vec3& a = positions[p_src.indices[t * 3]];
        const vec3& b = positions[p_src.indices[t * 3 + 1]];
        const vec3& c = positions[p_src.indices[t * 3 + 2]];
        const vec3 lo = (glm::min(a, glm::min(b, c)) - band - origin) / voxel;
        const vec3 hi = (glm::max(a, glm::max(b, c)) + band - origin) / voxel;
        uvec3 i0, i1;
        for (int k = 0; k < 3; k++) {
            i0[k] = (uint32_t)std::clamp((int)std::floor(lo[k]), 0, (int)dims[k] - 1);
            i1[k] = (uint32_t)std::clamp((int)std::ceil(hi[k]), 0, (int)dims[k] - 1);
        }
        for (uint32_t z = i0.z; z <= i1.z; z++) {
            for (uint32_t y = i0.y; y <= i1.y; y++) {
                for (uint32_t x = i0.x; x <= i1.x; x++) {
                    const vec3 p = point(x, y, z);
                    const vec3 q = _closest_on_triangle(p, a, b, c);
                    const float d2 = dot(p - q, p - q);
                    const size_t i = index(x, y, z);
                    if (d2 < best[i]) {
                        best[i] = d2;
                        owner[i] = t;
                    }
                }
            }
        }
    }

    auto relax = [&](uint32_t x, uint32_t y, uint32_t z, int dx, int dy, int dz) {
        const int nx = (int)x + dx, ny = (int)y + dy, nz = (int)z + dz;
        if (nx < 0 || ny < 0 || nz < 0 || nx >= (int)dims.x || ny >= (int)dims.y || nz >= (int)dims.z) return;
        const uint32_t t = owner[index((uint32_t)nx, (uint32_t)ny, (uint32_t)nz)];
        const size_t i = index(x, y, z);
        if (t == SDF_TRI_NONE || t == owner[i]) return;
        const vec3 p = point(x, y, z);
        const vec3 q = _closest_on_triangle(p, positions[p_src.indices[t * 3]], positions[p_src.indices[t * 3 + 1]], positions[p_src.indices[t * 3 + 2]]);
        const float d2 = dot(p - q, p - q);
        if (d2 < best[i]) {
            best[i] = d2;
            owner[i] = t;
        }
    };
    for (uint32_t s = 0; s < SDF_SWEEPS; s++) {
        for (uint32_t z = 0; z < dims.z; z++) {
            for (uint32_t y = 0; y < dims.y; y++) {
                for (uint32_t x = 0; x < dims.x; x++) {
                    for (int dz = -1; dz <= 0; dz++) {
                        for (int dy = -1; dy <= 1; dy++) {
                            for (int dx = -1; dx <= 1; dx++) {
                                if (dz == 0 && (dy > 0 || (dy == 0 && dx >= 0))) continue;
                                relax(x, y, z, dx, dy, dz);
                            }
                        }
                    }
                }
            }
        }
        for (uint32_t z = dims.z; z-- > 0;) {
            for (uint32_t y = dims.y; y-- > 0;) {
                for (uint32_t x = dims.x; x-- > 0;) {
                    for (int dz = 0; dz <= 1; dz++) {
                        for (int dy = -1; dy <= 1; dy++) {
                            for (int dx = -1; dx <= 1; dx++) {
                                if (dz == 0 && (dy < 0 || (dy == 0 && dx <= 0))) continue;
                                relax(x, y, z, dx, dy, dz);
                            }
                        }
                    }
                }
            }
        }
    }

    const float near = SDF_NEAR_VOXELS * voxel;
    std::vector<uint8_t> outside(count, 0);
    std::deque<uvec3> open;
    auto seed = [&](uint32_t x, uint32_t y, uint32_t z) {
        const size_t i = index(x, y, z);
        if (outside[i] || std::sqrt(best[i]) < near) return;
        outside[i] = 1;
        open.push_back(uvec3(x, y, z));
    };
    for (uint32_t z = 0; z < dims.z; z++) {
        for (uint32_t y = 0; y < dims.y; y++) {
            for (uint32_t x = 0; x < dims.x; x++) {
                if (x == 0 || y == 0 || z == 0 || x == dims.x - 1 || y == dims.y - 1 || z == dims.z - 1) seed(x, y, z);
            }
        }
    }
    while (!open.empty()) {
        const uvec3 v = open.front();
        open.pop_front();
        if (v.x > 0) seed(v.x - 1, v.y, v.z);
        if (v.y > 0) seed(v.x, v.y - 1, v.z);
        if (v.z > 0) seed(v.x, v.y, v.z - 1);
        if (v.x + 1 < dims.x) seed(v.x + 1, v.y, v.z);
        if (v.y + 1 < dims.y) seed(v.x, v.y + 1, v.z);
        if (v.z + 1 < dims.z) seed(v.x, v.y, v.z + 1);
    }

    r_sdf.header.dims = dims;
    r_sdf.header.voxel = voxel;
    r_sdf.header.origin = origin;
    r_sdf.voxels.resize(count);
    for (uint32_t z = 0; z < dims.z; z++) {
        for (uint32_t y = 0; y < dims.y; y++) {
            for (uint32_t x = 0; x < dims.x; x++) {
                const size_t i = index(x, y, z);
                const uint32_t t = owner[i];
                float d = t == SDF_TRI_NONE ? FLT_MAX : std::sqrt(best[i]);
                if (t != SDF_TRI_NONE && d < near) {
                    const vec3& a = positions[p_src.indices[t * 3]];
                    const vec3& b = positions[p_src.indices[t * 3 + 1]];
                    const vec3& c = positions[p_src.indices[t * 3 + 2]];
                    const vec3 p = point(x, y, z);
                    if (dot(p - _closest_on_triangle(p, a, b, c), cross(b - a, c - a)) < 0.0f) d = -d;
                } else if (!outside[i]) {
                    d = -d;
                }
                const float q = std::clamp(std::round(d / voxel * LMESH_SDF_STEPS_PER_VOXEL), -127.0f, 127.0f);
                const uint32_t slot = t == SDF_TRI_NONE || t >= p_src.tri_slots.size() ? 0u : std::min(p_src.tri_slots[t], 255u);
                r_sdf.voxels[i] = (uint16_t)((uint8_t)(int8_t)q | (slot << 8));
            }
        }
    }
    return nullptr;
}

void lmesh_sdf_append(std::vector<uint8_t>& r_out, const LMeshSdf& p_sdf)
{
    if (p_sdf.empty()) return;
    const size_t at = r_out.size();
    r_out.resize(at + sizeof(LMeshSdfHeader) + p_sdf.voxels.size() * sizeof(uint16_t));
    std::memcpy(r_out.data() + at, &p_sdf.header, sizeof(LMeshSdfHeader));
    std::memcpy(r_out.data() + at + sizeof(LMeshSdfHeader), p_sdf.voxels.data(), p_sdf.voxels.size() * sizeof(uint16_t));
}

const char* lmesh_sdf_parse(const uint8_t* p_data, size_t p_size, LMeshSdf& r_sdf)
{
    r_sdf = {};
    if (p_size == 0) return nullptr;
    if (p_size < sizeof(LMeshSdfHeader)) return "truncated sdf section";
    std::memcpy(&r_sdf.header, p_data, sizeof(LMeshSdfHeader));
    const uvec3 d = r_sdf.header.dims;
    if (d.x == 0 || d.y == 0 || d.z == 0 || d.x > LMESH_SDF_MAX_RES || d.y > LMESH_SDF_MAX_RES || d.z > LMESH_SDF_MAX_RES || !(r_sdf.header.voxel > 0.0f)) return "bad sdf header";
    const size_t count = (size_t)d.x * d.y * d.z;
    if (p_size != sizeof(LMeshSdfHeader) + count * sizeof(uint16_t)) return "sdf section size mismatch";
    r_sdf.voxels.resize(count);
    std::memcpy(r_sdf.voxels.data(), p_data + sizeof(LMeshSdfHeader), count * sizeof(uint16_t));
    return nullptr;
}

}
