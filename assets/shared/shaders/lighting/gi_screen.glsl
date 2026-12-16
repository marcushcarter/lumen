#ifndef GI_SCREEN_GLSL
#define GI_SCREEN_GLSL

#include "lighting/ss_common.glsl"

vec4 gi_screen_radiance(uint p_color_index, uint p_motion_index, uint p_sampler_index, vec2 p_uv, ivec2 p_full, float p_scale, float p_max) {
    if (p_color_index == SS_NONE || !ss_inside(p_uv, p_full)) return vec4(0.0, 0.0, 0.0, -1.0);
    const ivec2 hp = min(ivec2(p_uv * vec2(p_full)), p_full - 1);
    const vec2 prev_uv = p_uv - texelFetch(u_textures[nonuniformEXT(p_motion_index)], hp, 0).rg;
    if (!ss_inside(prev_uv, p_full)) return vec4(0.0, 0.0, 0.0, -1.0);
    const vec4 c = textureLod(sampler2D(u_textures[nonuniformEXT(p_color_index)], u_samplers[nonuniformEXT(p_sampler_index)]), prev_uv, 0.0);
    if (!ss_finite(c)) return vec4(0.0, 0.0, 0.0, -1.0);
    return vec4(ss_clamp_luminance(c.rgb * p_scale, p_max), 1.0);
}

#endif
