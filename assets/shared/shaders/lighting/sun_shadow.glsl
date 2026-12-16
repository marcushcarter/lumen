#ifndef SUN_SHADOW_GLSL
#define SUN_SHADOW_GLSL

#include "common/direct_light.glsl"

const uint SUN_SHADOW_NONE = 0xFFFFFFFFu;
const float SUN_SHADOW_MARGIN = 0.01;
const float SUN_SHADOW_BLEND = 0.1;
const float SUN_SHADOW_WIDE_BIAS = 1.5;

layout(buffer_reference, scalar) readonly buffer SunShadowBuffer {
    uint index[SUN_CASCADE_COUNT];
    uint sampler_index;
    uint _pad;
};

float sun_tap(uint p_index, uint p_sampler, vec2 p_uv, float p_ref) {
    return texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(p_sampler)]), vec3(p_uv, p_ref));
}

float sun_pcf(uint p_index, uint p_sampler, vec2 p_uv, float p_ref, bool p_wide) {
    const vec2 texel = 1.0 / vec2(textureSize(u_textures[nonuniformEXT(p_index)], 0));
    if (!p_wide) {
        const vec2 h = texel * 0.5;
        return 0.25 * (sun_tap(p_index, p_sampler, p_uv + vec2(-h.x, -h.y), p_ref) + sun_tap(p_index, p_sampler, p_uv + vec2(h.x, -h.y), p_ref) + sun_tap(p_index, p_sampler, p_uv + vec2(-h.x, h.y), p_ref) + sun_tap(p_index, p_sampler, p_uv + vec2(h.x, h.y), p_ref));
    }
    const vec2 tc = p_uv / texel;
    const vec2 base = floor(tc + 0.5);
    const vec2 st = tc + 0.5 - base;
    const vec2 origin = (base - 0.5) * texel;
    const vec2 w0 = 3.0 - 2.0 * st;
    const vec2 w1 = 1.0 + 2.0 * st;
    const vec2 o0 = ((2.0 - st) / w0 - 1.0) * texel;
    const vec2 o1 = (st / w1 + 1.0) * texel;
    return (w0.x * w0.y * sun_tap(p_index, p_sampler, origin + vec2(o0.x, o0.y), p_ref) + w1.x * w0.y * sun_tap(p_index, p_sampler, origin + vec2(o1.x, o0.y), p_ref) + w0.x * w1.y * sun_tap(p_index, p_sampler, origin + vec2(o0.x, o1.y), p_ref) + w1.x * w1.y * sun_tap(p_index, p_sampler, origin + vec2(o1.x, o1.y), p_ref)) * (1.0 / 16.0);
}

bool sun_map(SunShadowBuffer p_s, DirectLightBuffer p_l, uint p_c, vec3 p_world, vec3 p_n, uint p_quality, out float r_lit, out float r_edge) {
    r_lit = 1.0;
    r_edge = 1.0;
    const uint index = p_s.index[p_c];
    const vec4 params = p_l.cascade_params[p_c];
    if (index == SUN_SHADOW_NONE || params.z == 0.0) return false;
    const vec3 s = (p_l.cascade_view_proj[p_c] * vec4(p_world + p_n * params.x, 1.0)).xyz;
    r_edge = max(abs(s.x), abs(s.y));
    if (r_edge >= 1.0 - SUN_SHADOW_MARGIN || s.z >= 1.0) return false;
    const vec2 uv = s.xy * 0.5 + 0.5;
    const float ref = max(s.z, 0.0) - params.y * (p_c == SUN_NEAR_FIELD || p_c == SUN_DYNAMIC0 ? 1.0 : SUN_SHADOW_WIDE_BIAS);
    if (p_quality == 0u) r_lit = sun_tap(index, p_s.sampler_index, uv, ref);
    else r_lit = sun_pcf(index, p_s.sampler_index, uv, ref, p_c != SUN_NEAR_FIELD && p_c != SUN_DYNAMIC0);
    return true;
}

float sun_far(SunShadowBuffer p_s, DirectLightBuffer p_l, vec3 p_world, vec3 p_n, uint p_quality) {
    const uint chain[3] = uint[3](SUN_STATIC0, SUN_STATIC1, SUN_TERRAIN);
    for (uint i = 0u; i < 3u; i++) {
        float lit, edge;
        if (!sun_map(p_s, p_l, chain[i], p_world, p_n, p_quality, lit, edge)) continue;
        const float fade = smoothstep(1.0 - SUN_SHADOW_BLEND, 1.0 - SUN_SHADOW_MARGIN, edge);
        if (fade <= 0.0) return lit;
        float next = 1.0;
        for (uint j = i + 1u; j < 3u; j++) {
            float next_edge;
            if (sun_map(p_s, p_l, chain[j], p_world, p_n, p_quality, next, next_edge)) break;
        }
        return mix(lit, next, fade);
    }
    return 1.0;
}

float sun_terrain(SunShadowBuffer p_s, DirectLightBuffer p_l, vec3 p_world, vec3 p_n, uint p_quality) {
    float lit, edge;
    if (!sun_map(p_s, p_l, SUN_TERRAIN, p_world, p_n, p_quality, lit, edge)) return 1.0;
    return mix(lit, 1.0, smoothstep(1.0 - SUN_SHADOW_BLEND, 1.0 - SUN_SHADOW_MARGIN, edge));
}

float sun_visibility(SunShadowBuffer p_s, DirectLightBuffer p_l, vec3 p_world, vec3 p_n, uint p_quality) {
    float vis = 1.0;
    bool dynamic = false;
    for (uint c = SUN_DYNAMIC0; c <= SUN_DYNAMIC1; c++) {
        float lit, edge;
        if (!sun_map(p_s, p_l, c, p_world, p_n, p_quality, lit, edge)) continue;
        dynamic = true;
        const float fade = smoothstep(1.0 - SUN_SHADOW_BLEND, 1.0 - SUN_SHADOW_MARGIN, edge);
        float near = min(lit, sun_terrain(p_s, p_l, p_world, p_n, p_quality));
        if (fade > 0.0) {
            float next = 1.0;
            float next_edge;
            if (c == SUN_DYNAMIC0 && sun_map(p_s, p_l, SUN_DYNAMIC1, p_world, p_n, p_quality, next, next_edge)) next = min(next, sun_terrain(p_s, p_l, p_world, p_n, p_quality));
            else next = sun_far(p_s, p_l, p_world, p_n, p_quality);
            near = mix(near, next, fade);
        }
        vis = near;
        break;
    }
    if (!dynamic) vis = sun_far(p_s, p_l, p_world, p_n, p_quality);
    float lit, edge;
    if (vis > 0.0 && sun_map(p_s, p_l, SUN_NEAR_FIELD, p_world, p_n, p_quality, lit, edge)) vis = min(vis, mix(lit, 1.0, smoothstep(1.0 - SUN_SHADOW_BLEND, 1.0 - SUN_SHADOW_MARGIN, edge)));
    return vis;
}

bool sun_far_covered(SunShadowBuffer p_s, DirectLightBuffer p_l, vec3 p_world) {
    const uint chain[2] = uint[2](SUN_STATIC0, SUN_STATIC1);
    for (uint i = 0u; i < 2u; i++) {
        const uint c = chain[i];
        if (p_s.index[c] == SUN_SHADOW_NONE || p_l.cascade_params[c].z == 0.0) continue;
        const vec3 s = (p_l.cascade_view_proj[c] * vec4(p_world, 1.0)).xyz;
        if (max(abs(s.x), abs(s.y)) < 1.0 - SUN_SHADOW_MARGIN && s.z < 1.0) return true;
    }
    return false;
}

#endif
