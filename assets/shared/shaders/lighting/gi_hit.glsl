#ifndef GI_HIT_GLSL
#define GI_HIT_GLSL

const float PI = 3.14159265359;
const float RANGE = 96.0;
const float OFFSET_BASE = 0.05;
const float MIN_HIT_OFFSETS = 0.5;
const float SELF_HIT_VOXELS = 2.0;
const float OFFSET_RADIUS = 0.25;
const float BOUNCE_ALBEDO_MAX = 0.8;
const float RADIANCE_MAX = 16.0;
const float NEAR_RANGE = 0.75;
const float GI_HIT_VOXELS = 0.35;
const float SHADOW_RANGE = 128.0;
const uint SHADOW_STEP_CAP = 16u;
const float SHADOW_CONE = 0.1;
const float SHADOW_OFFSET_VOXELS = 1.5;
const uint NEAR_STEP_CAP = 32u;
const uint GLOBAL_STEP_CAP = 32u;
const float CONE = 0.02;
const float BOUNCE_FEEDBACK = 0.9;
const uint BOUNCE_LEVEL_BIAS = 1u;
const vec3 LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 g_hit_default = vec3(0.0);
vec2 g_rc_rand = vec2(0.5);
bool g_hit_missed = false;
uint g_hit_level = 0u;
uint g_bounce_value = RC_VALUE_RECENT;

bool sun_occluded(Vertex p_x, vec3 p_l) {
    if (pc.info.level_count == 0u) return false;
    const vec3 origin = p_x.position + p_x.normal * max(p_x.offset, pc.info.level[0].w * SHADOW_OFFSET_VOXELS);
    float t;
    uint level;
    return gsdf_trace_cone(pc.sdf, pc.info, origin, p_l, SHADOW_RANGE, SHADOW_STEP_CAP, SHADOW_CONE, t, level);
}

vec3 hit_radiance(Vertex p_x) {
    const vec3 diffuse = min(p_x.base * (1.0 - p_x.metallic), vec3(BOUNCE_ALBEDO_MAX));
    const vec3 l = -pc.direct_light.direction;
    const float n_dot_l = dot(p_x.normal, l);
    float lit = 0.0;
    if (n_dot_l > 0.0) {
        lit = sun_occluded(p_x, l) ? 0.0 : 1.0;
        if (lit > 0.0) lit = min(lit, heightfield_shadow(p_x.position, p_x.normal));
    }
    vec3 bounce;
    const uint bounce_level = min(rc_level(pc.cache, p_x.position) + BOUNCE_LEVEL_BIAS, uint(RC_LEVEL_MAX));
    g_hit_missed = !rc_lookup_at(pc.cache, rc_jitter_level(pc.cache, p_x.position, p_x.normal, bounce_level, g_rc_rand), p_x.normal, bounce_level, g_bounce_value, bounce);
    if (g_hit_missed) bounce = g_hit_default;
    bounce *= BOUNCE_FEEDBACK;
    g_hit_level = bounce_level;
    return diffuse * (pc.direct_light.illuminance * (max(n_dot_l, 0.0) * lit / PI) + bounce) + p_x.emissive;
}

#endif
