#ifndef GI_WORLD_GLSL
#define GI_WORLD_GLSL

#include "lighting/radiance_cache.glsl"

const float GI_WORLD_SHADOW_BIAS_VOXELS = 1.0;
const float GI_WORLD_TERRAIN_SHADOW_BIAS = 0.5;
const float GI_WORLD_TERRAIN_FAR = 100000.0;
const float GI_WORLD_EMISSIVE_MAX = 32.0;
const float GI_WORLD_PI = 3.14159265359;
const uint GI_WORLD_SDF_STEPS = 40u;

const float GI_SOURCE_SCREEN = 1.0;
const float GI_SOURCE_SDF = 2.0;
const float GI_SOURCE_HEIGHTFIELD = 3.0;
const float GI_SOURCE_SKY = 4.0;
const float GI_SOURCE_CACHE = 5.0;

struct GiWorld {
    DirectLightBuffer light;
    SunShadowBuffer shadows;
    SdfClipmapBuffer clipmap;
    UintBuffer materials;
    TerrainBuffer terrain;
    RadianceCacheBuffer cache;
    vec3 camera;
};

struct GiHit {
    vec3 pos;
    vec3 normal;
    vec3 albedo;
    vec3 emitted;
    vec3 radiance;
    float source;
    bool hit;
};

vec3 gi_world_direct(GiWorld p_w, vec3 p_albedo, vec3 p_emissive, vec3 p_pos, vec3 p_n, float p_bias) {
    const float n_dot_l = max(dot(p_n, -p_w.light.direction), 0.0);
    float sun = n_dot_l;
    if (n_dot_l > 0.0 && any(notEqual(uvec2(p_w.shadows), uvec2(0u)))) sun *= sun_far(p_w.shadows, p_w.light, p_pos + p_n * p_bias, p_n, 0u);
    vec3 emissive = p_emissive * p_w.light.light_scale;
    const float e = dot(emissive, RC_LUMA);
    if (e > GI_WORLD_EMISSIVE_MAX) emissive *= GI_WORLD_EMISSIVE_MAX / e;
    return p_albedo * p_w.light.illuminance * (sun / GI_WORLD_PI) + emissive;
}

vec3 gi_world_irradiance(GiWorld p_w, vec3 p_pos, vec3 p_n, vec2 p_u) {
    vec3 cached;
    if (rc_read(p_w.cache, p_w.camera, p_pos, p_n, p_u, cached)) return cached;
    return sky_ambient(p_w.light, p_n);
}

GiHit gi_world_trace(GiWorld p_w, vec3 p_start, vec3 p_dir, float p_t_min) {
    GiHit h;
    h.pos = vec3(0.0);
    h.normal = vec3(0.0, 1.0, 0.0);
    h.albedo = vec3(0.0);
    h.emitted = vec3(0.0);
    h.radiance = vec3(0.0);
    h.source = GI_SOURCE_SKY;
    h.hit = false;
    if (sdf_on(p_w.clipmap)) {
        float t;
        uint level;
        uint steps;
        if (sdf_march(p_w.clipmap, p_start, p_dir, p_t_min, SDF_MAX_DISTANCE, SDF_ALL_LEVELS, GI_WORLD_SDF_STEPS, t, level, steps)) {
            h.pos = p_start + p_dir * t;
            const SdfSurface s = sdf_surface(p_w.clipmap, p_w.materials, level, h.pos);
            h.normal = sdf_normal(p_w.clipmap, level, h.pos);
            h.albedo = s.base;
            h.emitted = gi_world_direct(p_w, s.base, s.emissive, h.pos, h.normal, p_w.clipmap.levels[level].voxel * GI_WORLD_SHADOW_BIAS_VOXELS);
            h.source = GI_SOURCE_SDF;
            h.hit = true;
            return h;
        }
        if (steps >= GI_WORLD_SDF_STEPS && t < SDF_MAX_DISTANCE) {
            vec3 cached;
            if (rc_read(p_w.cache, p_w.camera, p_start + p_dir * t, -p_dir, vec2(0.5), cached)) {
                h.pos = p_start + p_dir * t;
                h.radiance = cached;
                h.source = GI_SOURCE_CACHE;
                return h;
            }
        }
    }
    float tt;
    if (any(notEqual(uvec2(p_w.terrain), uvec2(0u))) && terrain_trace(p_w.terrain, p_start, p_dir, GI_WORLD_TERRAIN_FAR, tt)) {
        h.pos = p_start + p_dir * tt;
        h.normal = terrain_normal(p_w.terrain, h.pos);
        h.albedo = SDF_TERRAIN_ALBEDO;
        h.emitted = gi_world_direct(p_w, SDF_TERRAIN_ALBEDO, vec3(0.0), h.pos, h.normal, GI_WORLD_TERRAIN_SHADOW_BIAS);
        h.source = GI_SOURCE_HEIGHTFIELD;
        h.hit = true;
        return h;
    }
    h.radiance = sky_radiance(p_w.light, p_dir);
    return h;
}

vec3 gi_world_shade(GiWorld p_w, GiHit p_h, vec2 p_u) {
    if (!p_h.hit) return p_h.radiance;
    return p_h.emitted + p_h.albedo * gi_world_irradiance(p_w, p_h.pos, p_h.normal, p_u);
}

#endif
