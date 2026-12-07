#ifndef SDF_SCENE_SHADE_GLSL
#define SDF_SCENE_SHADE_GLSL

#include "sdf/scene_vertex.glsl"

const uint CASCADE_MAX_PLANES = 16u;
const float CASCADE_PLANE_SLACK = 0.05;
const float CASCADE_EDGE = 0.02;

bool cascade_inside(uint p_cascade, vec3 p_world) {
    const uint count = pc.direct_light.cascade_plane_count[p_cascade];
    const uint base = p_cascade * CASCADE_MAX_PLANES;
    for (uint i = 0u; i < count; i++) {
        const vec4 plane = pc.direct_light.cascade_planes[base + i];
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

bool bounce_shadow_map(vec3 p_world, vec3 p_n, out float r_lit) {
    r_lit = 1.0;
    for (uint c = 0u; c < CASCADE_COUNT; c++) {
        const uint index = pc.cascade_index[c];
        const vec4 params = pc.direct_light.cascade_params[c];
        if (index == SHADOW_MAP_NONE || params.z == 0.0) continue;
        const vec3 s = (pc.direct_light.cascade_view_proj[c] * vec4(p_world + p_n * params.x, 1.0)).xyz;
        if (max(abs(s.x), abs(s.y)) >= 1.0 - CASCADE_EDGE || s.z >= 1.0 || s.z <= 0.0) continue;
        if (!cascade_inside(c, p_world) || !cascade_receiver(c, s, 2.0 * params.y)) continue;
        const float bias = c == 0u ? params.y : params.y * WIDE_BIAS_SCALE;
        r_lit = c == 0u ? shadow_pcf(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - bias) : shadow_pcf_wide(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - bias);
        return true;
    }
    return false;
}

#endif
