#ifndef SDF_TRACE_GLSL
#define SDF_TRACE_GLSL

#include "lighting/sdf_common.glsl"

const uint SDF_MAX_STEPS = 96u;
const float SDF_HIT_VOXELS = 0.1;
const uint SDF_REFINE_STEPS = 2u;
const float SDF_MIN_STEP_VOXELS = 0.25;
const float SDF_BIAS_VOXELS = 1.5;
const uint SDF_ALL_LEVELS = 0xFFu;
const uint SDF_DEBUG_STEPS = 256u;

bool sdf_on(SdfClipmapBuffer p_c) {
    return sdf_bound(p_c) && p_c.valid_mask != 0u;
}

bool sdf_inside(SdfLevel p_level, vec3 p_p) {
    return all(greaterThan(p_p, p_level.min)) && all(lessThan(p_p, p_level.max));
}

int sdf_level(SdfClipmapBuffer p_c, vec3 p_p) {
    const uint count = p_c.level_count;
    const uint mask = p_c.valid_mask;
    for (uint l = 0u; l < count; l++) {
        if ((mask & (1u << l)) == 0u) continue;
        if (sdf_inside(p_c.levels[l], p_p)) return int(l);
    }
    return -1;
}

int sdf_level_above(SdfClipmapBuffer p_c, int p_from, vec3 p_p) {
    const uint count = p_c.level_count;
    const uint mask = p_c.valid_mask;
    for (uint l = uint(p_from + 1); l < count; l++) {
        if ((mask & (1u << l)) == 0u) continue;
        if (sdf_inside(p_c.levels[l], p_p)) return int(l);
    }
    return -1;
}

float sdf_sample(SdfClipmapBuffer p_c, SdfLevel p_level, vec3 p_p) {
    const vec3 uvw = p_p / (p_level.voxel * float(p_c.resolution));
    const float v = textureLod(sampler3D(u_textures3d[nonuniformEXT(p_level.distance_index)], u_samplers[nonuniformEXT(p_c.sampler_index)]), uvw, 0.0).r;
    return v * p_level.band;
}

float sdf_voxel_at(SdfClipmapBuffer p_c, vec3 p_p) {
    const int l = sdf_level(p_c, p_p);
    return l < 0 ? 0.0 : p_c.levels[l].voxel;
}

bool sdf_march(SdfClipmapBuffer p_c, vec3 p_o, vec3 p_d, float p_t_min, float p_t_max, uint p_extra_levels, uint p_max_steps, out float r_t, out uint r_level, out uint r_steps) {
    const float t_max = min(p_t_max, SDF_MAX_DISTANCE);
    r_t = t_max;
    r_level = 0u;
    r_steps = 0u;
    float t = p_t_min;
    int current = sdf_level(p_c, p_o + p_d * t);
    if (current < 0) return false;
    const int top = int(min(uint(current) + p_extra_levels, p_c.level_count - 1u));
    SdfLevel level = p_c.levels[current];
    const uint sampler_index = p_c.sampler_index;
    const float inv_extent = 1.0 / float(p_c.resolution);
    for (uint i = 0u; i < p_max_steps; i++) {
        r_steps = i + 1u;
        if (t >= t_max) return false;
        const vec3 p = p_o + p_d * t;
        if (!sdf_inside(level, p)) {
            current = sdf_level_above(p_c, current, p);
            if (current < 0 || current > top) return false;
            level = p_c.levels[current];
        }
        const vec3 uvw = p * (inv_extent / level.voxel);
        const float d = textureLod(sampler3D(u_textures3d[nonuniformEXT(level.distance_index)], u_samplers[nonuniformEXT(sampler_index)]), uvw, 0.0).r * level.band;
        if (d < level.voxel * SDF_HIT_VOXELS) {
            float refined = t + d;
            for (uint k = 0u; k < SDF_REFINE_STEPS; k++) refined = max(refined + sdf_sample(p_c, level, p_o + p_d * refined), p_t_min);
            r_t = max(refined, p_t_min);
            r_level = uint(current);
            return true;
        }
        t += max(d, level.voxel * SDF_MIN_STEP_VOXELS);
    }
    r_t = min(t, t_max);
    return false;
}

bool sdf_trace(SdfClipmapBuffer p_c, vec3 p_o, vec3 p_d, float p_t_min, float p_t_max, out float r_t, out uint r_level) {
    uint steps;
    return sdf_march(p_c, p_o, p_d, p_t_min, p_t_max, SDF_ALL_LEVELS, SDF_MAX_STEPS, r_t, r_level, steps);
}

vec3 sdf_normal(SdfClipmapBuffer p_c, uint p_level, vec3 p_p) {
    const SdfLevel level = p_c.levels[p_level];
    const float e = level.voxel;
    const vec2 k = vec2(1.0, -1.0);
    const vec3 g = k.xyy * sdf_sample(p_c, level, p_p + k.xyy * e)
        + k.yyx * sdf_sample(p_c, level, p_p + k.yyx * e)
        + k.yxy * sdf_sample(p_c, level, p_p + k.yxy * e)
        + k.xxx * sdf_sample(p_c, level, p_p + k.xxx * e);
    const float len = length(g);
    return len > 1e-6 ? g / len : vec3(0.0, 1.0, 0.0);
}

struct SdfSurface {
    vec3 base;
    vec3 emissive;
    float roughness;
    float metallic;
};

const vec3 SDF_DEFAULT_BASE = vec3(0.5);

SdfSurface sdf_surface(SdfClipmapBuffer p_c, UintBuffer p_materials, uint p_level, vec3 p_p) {
    SdfSurface s;
    s.base = SDF_DEFAULT_BASE;
    s.emissive = vec3(0.0);
    s.roughness = 1.0;
    s.metallic = 0.0;
    const SdfLevel level = p_c.levels[p_level];
    const int n = int(p_c.resolution);
    const ivec3 v = ivec3(floor(p_p / level.voxel));
    const uint m = texelFetch(u_utextures3d[nonuniformEXT(level.material_index)], ((v % n) + n) % n, 0).r;
    if (m == SDF_MATERIAL_TERRAIN) {
        s.base = SDF_TERRAIN_ALBEDO;
        return s;
    }
    if (m == SDF_MATERIAL_NONE || !any(notEqual(uvec2(p_materials), uvec2(0u)))) return s;
    const uint at = (m & SDF_MATERIAL_INDEX_MASK) * 4u;
    const uint t = m >> SDF_MATERIAL_TINT_SHIFT;
    const vec3 tint = srgb_to_linear(vec3(float(t & 15u), float((t >> 4u) & 15u), float((t >> 8u) & 15u)) / 15.0);
    const vec2 w0 = unpackHalf2x16(p_materials.data[at]);
    const vec2 w1 = unpackHalf2x16(p_materials.data[at + 1u]);
    const vec2 w2 = unpackHalf2x16(p_materials.data[at + 2u]);
    const vec2 w3 = unpackHalf2x16(p_materials.data[at + 3u]);
    s.base = tint * vec3(w0, w1.x);
    s.roughness = w1.y;
    s.metallic = w3.y;
    s.emissive = vec3(w2, w3.x);
    return s;
}

#endif
