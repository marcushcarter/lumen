#ifndef GI_TRACE_GLSL
#define GI_TRACE_GLSL

const float PI = 3.14159265359;
const float RAY_FAR = 256.0;
const float SHADOW_FAR = 1000.0;
const float RAY_OFFSET_MIN = 0.02;
const float RAY_OFFSET_DISTANCE = 0.002;
const float HIT_OFFSET = 0.02;
const float RADIANCE_MAX = 16.0;
const float TERRAIN_ALBEDO = 0.4;
const float BOUNCE_ALBEDO_MAX = 0.9;
const uint GI_SDF_EXTRA_LEVELS = 2u;

struct HitSurface {
    vec3 position;
    vec3 normal;
    vec3 base;
    float metallic;
    vec3 emissive;
};

ProxyScene g_scene;
bool g_sdf;
bool g_seed = false;

void gi_trace_init() {
    g_sdf = sdf_on(pc.sdf);
    g_scene.geometry = pc.geometry;
    g_scene.skinned = pc.skinned;
    g_scene.materials = pc.materials;
    g_scene.tlas[0] = ProxyTlas(pc.static_nodes, pc.static_instances, pc.counts & 0xFFFFu);
    g_scene.tlas[1] = ProxyTlas(pc.dynamic_nodes, pc.dynamic_instances, pc.counts >> 16u);
}

bool terrain_on() {
    return any(notEqual(uvec2(pc.terrain), uvec2(0u)));
}

bool cache_on() {
    return any(notEqual(uvec2(pc.cache), uvec2(0u)));
}

bool shadows_on() {
    return any(notEqual(uvec2(pc.shadows), uvec2(0u)));
}

vec3 cosine_dir(vec3 p_n, float p_u, float p_v) {
    const float r = sqrt(p_u);
    const float phi = 2.0 * PI * p_v;
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + p_n * sqrt(max(1.0 - p_u, 0.0)));
}

float ray_offset(vec3 p_position, float p_view_distance) {
    const float base = max(RAY_OFFSET_MIN, p_view_distance * RAY_OFFSET_DISTANCE);
    return g_sdf ? max(base, sdf_voxel_at(pc.sdf, p_position) * SDF_BIAS_VOXELS) : base;
}

bool trace_sdf_hit(vec3 p_o, vec3 p_d, float p_max, out HitSurface r_s) {
    r_s = HitSurface(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0), 0.0, vec3(0.0));
    float t;
    uint level;
    const bool hit = sdf_march(pc.sdf, p_o, p_d, sdf_voxel_at(pc.sdf, p_o) * SDF_BIAS_VOXELS, p_max, GI_SDF_EXTRA_LEVELS, t, level);
    float terrain_t;
    if (terrain_on() && terrain_trace(pc.terrain, p_o, p_d, hit ? t : p_max, terrain_t)) {
        r_s.position = p_o + p_d * terrain_t;
        r_s.normal = terrain_normal(pc.terrain, r_s.position);
        r_s.base = vec3(TERRAIN_ALBEDO);
        return true;
    }
    if (!hit) return false;
    r_s.position = p_o + p_d * t;
    r_s.normal = sdf_normal(pc.sdf, level, r_s.position);
    const SdfSurface ss = sdf_surface(pc.sdf, pc.materials, level, r_s.position);
    r_s.base = ss.base;
    r_s.metallic = ss.metallic;
    r_s.emissive = ss.emissive;
    return true;
}

bool trace_hit(vec3 p_o, vec3 p_d, float p_max, out HitSurface r_s) {
    if (g_sdf) return trace_sdf_hit(p_o, p_d, p_max, r_s);
    r_s = HitSurface(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0), 0.0, vec3(0.0));
    ProxyHit hit;
    const bool proxy = proxy_trace(g_scene, p_o, p_d, p_max, false, hit);
    const float limit = proxy ? hit.t : p_max;
    float terrain_t;
    if (terrain_on() && terrain_trace(pc.terrain, p_o, p_d, limit, terrain_t)) {
        r_s.position = p_o + p_d * terrain_t;
        r_s.normal = terrain_normal(pc.terrain, r_s.position);
        r_s.base = vec3(TERRAIN_ALBEDO);
        return true;
    }
    if (!proxy) return false;
    const ProxySurface ps = proxy_surface(g_scene, p_o, p_d, hit);
    r_s.position = ps.position;
    r_s.normal = ps.normal;
    r_s.base = ps.base;
    r_s.metallic = ps.metallic;
    r_s.emissive = ps.emissive;
    return true;
}

bool occluded(vec3 p_o, vec3 p_d, float p_max) {
    if (g_sdf) {
        float t;
        uint level;
        if (sdf_trace(pc.sdf, p_o, p_d, sdf_voxel_at(pc.sdf, p_o) * SDF_BIAS_VOXELS, p_max, t, level)) return true;
    } else {
        ProxyHit hit;
        if (proxy_trace(g_scene, p_o, p_d, p_max, true, hit)) return true;
    }
    float terrain_t;
    return terrain_on() && terrain_trace(pc.terrain, p_o, p_d, p_max, terrain_t);
}

float hit_sun(vec3 p_p, vec3 p_n, vec3 p_l) {
    if (shadows_on() && sun_far_covered(pc.shadows, pc.direct_light, p_p)) return sun_far(pc.shadows, pc.direct_light, p_p, p_n, 0u);
    return occluded(p_p + p_n * HIT_OFFSET, p_l, SHADOW_FAR) ? 0.0 : 1.0;
}

vec3 hit_radiance(HitSurface p_x) {
    const vec3 diffuse = p_x.base * (1.0 - p_x.metallic);
    vec3 radiance = p_x.emissive * pc.direct_light.light_scale;
    if (cache_on()) {
        vec4 cached;
        const bool found = gi_cache_lookup_smooth(pc.cache, p_x.position, p_x.normal, pc.camera.position.xyz, g_seed, pc.frame, cached);
        if (found) radiance += min(diffuse, vec3(BOUNCE_ALBEDO_MAX)) * cached.rgb;
    }
    const vec3 l = -pc.direct_light.direction;
    const float n_dot_l = dot(p_x.normal, l);
    if (n_dot_l > 0.0) radiance += diffuse / PI * pc.direct_light.illuminance * (n_dot_l * hit_sun(p_x.position, p_x.normal, l));
    return radiance;
}

vec3 world_radiance(vec3 p_origin, vec3 p_dir, float p_max) {
    HitSurface x;
    if (trace_hit(p_origin, p_dir, p_max, x)) return hit_radiance(x);
    return sky_radiance(pc.direct_light, p_dir);
}

vec3 radiance_clean(vec3 p_radiance) {
    if (!gi_finite(vec4(p_radiance, 0.0))) return vec3(0.0);
    return clamp(p_radiance, vec3(0.0), vec3(RADIANCE_MAX));
}

#endif

