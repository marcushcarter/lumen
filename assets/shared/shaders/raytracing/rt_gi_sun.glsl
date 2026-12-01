#ifndef RT_GI_SUN_GLSL
#define RT_GI_SUN_GLSL

const uint CASCADE_COUNT = 2u;
const uint SHADOW_MAP_NONE = 0xFFFFFFFFu;
const float CASCADE_MARGIN = 0.02;
const uint CASCADE_MAX_PLANES = 16u;
const float CASCADE_PLANE_SLACK = 0.05;
const float WIDE_BIAS_SCALE = 1.5;
const float CASCADE_RT_OFFSET = 2.0;

bool cascade_inside(uint p_cascade, vec3 p_world) {
    const uint count = pc.light.cascade_plane_count[p_cascade];
    const uint base = p_cascade * CASCADE_MAX_PLANES;
    for (uint i = 0u; i < count; i++) {
        const vec4 plane = pc.light.cascade_planes[base + i];
        if (dot(plane.xyz, p_world) + plane.w < CASCADE_PLANE_SLACK) return false;
    }
    return true;
}

bool cascade_receiver(uint p_cascade, vec3 p_s, float p_bias) {
    if (all(equal(uvec2(pc.receivers), uvec2(0u)))) return true;
    const uvec2 g = min(uvec2((p_s.xy * 0.5 + 0.5) * float(SUN_RECEIVER_SIZE)), uvec2(SUN_RECEIVER_SIZE - 1u));
    const uint deepest = pc.receivers.data[p_cascade * SUN_RECEIVER_CELLS + g.y * SUN_RECEIVER_SIZE + g.x];
    return deepest != 0u && p_s.z <= uintBitsToFloat(deepest) + p_bias;
}

bool cascade_visibility(vec3 p_world, vec3 p_n, out float r_lit) {
    r_lit = 1.0;
    const float rt_offset = CASCADE_RT_OFFSET * (RAY_TMIN + RAY_TMIN_DISTANCE * distance(p_world, pc.camera.position.xyz));
    for (uint c = 0u; c < CASCADE_COUNT; c++) {
        const uint index = pc.cascade_index[c];
        const vec4 params = pc.light.cascade_params[c];
        if (index == SHADOW_MAP_NONE || params.z == 0.0) continue;
        const vec3 s = (pc.light.cascade_view_proj[c] * vec4(p_world + p_n * (params.x + rt_offset), 1.0)).xyz;
        if (max(abs(s.x), abs(s.y)) >= 1.0 - CASCADE_MARGIN || s.z >= 1.0 || s.z <= 0.0) continue;
        if (!cascade_inside(c, p_world) || !cascade_receiver(c, s, 2.0 * params.y)) continue;
        const float bias = c == 0u ? params.y : params.y * WIDE_BIAS_SCALE;
        r_lit = texture(sampler2DShadow(u_textures[nonuniformEXT(index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(s.xy * 0.5 + 0.5, s.z - bias));
        return true;
    }
    return false;
}

float player_visibility(vec3 p_world, vec3 p_n) {
    if (pc.player_shadow_index == SHADOW_MAP_NONE) return 1.0;
    const vec4 params = pc.light.player_shadow_params;
    const vec4 h = pc.light.player_shadow_view_proj * vec4(p_world + p_n * params.x, 1.0);
    if (h.w <= 0.0) return 1.0;
    const vec3 s = h.xyz / h.w;
    const vec2 uv = s.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || s.z <= 0.0 || s.z >= 1.0) return 1.0;
    return texture(sampler2DShadow(u_textures[nonuniformEXT(pc.player_shadow_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv, s.z - params.y));
}

vec3 sun_light_gi(vec3 p_position, vec3 p_normal, vec3 p_albedo) {
    const vec3 l = -pc.light.direction;
    const float n_dot_l = dot(p_normal, l);
    if (n_dot_l <= 0.0) return vec3(0.0);
    float lit;
    if (!cascade_visibility(p_position, p_normal, lit)) return sun_light(p_position, p_normal, p_albedo);
    lit = min(lit, player_visibility(p_position, p_normal));
    if (lit <= 0.0) return vec3(0.0);
    if (terrain_present()) {
        const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, pc.camera.position.xyz);
        float t;
        if (trace_terrain(p_position + p_normal * bias, l, ray_tmin(p_position), RAY_FAR, t)) return vec3(0.0);
    }
    return p_albedo / PI * pc.light.illuminance * n_dot_l * lit;
}

#endif
