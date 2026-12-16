#ifndef GI_GUIDE_GLSL
#define GI_GUIDE_GLSL

#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require

#include "common/gbuffer.glsl"
#include "lighting/ss_common.glsl"

const float GI_GUIDE_DEPTH_MAX = 60000.0;
const float GI_BLUR_SETTLED = 8.0;
const float GI_BLUR_YOUNG = 4.0;
const float GI_BLUR_DEPTH_SIGMA = 0.05;
const float GI_BLUR_SPEC_ROUGH_FULL = 0.25;

uint gi_guide_pack(float p_depth, vec2 p_oct) {
    if (p_depth == SS_DEPTH_SKY) return 0u;
    const uvec2 o = uvec2(round(clamp(p_oct, 0.0, 1.0) * 255.0));
    return (packHalf2x16(vec2(min(p_depth, GI_GUIDE_DEPTH_MAX), 0.0)) & 0xFFFFu) | (o.x << 16u) | (o.y << 24u);
}

float gi_guide_depth(uint p_guide) {
    return unpackHalf2x16(p_guide).x;
}

vec3 gi_guide_normal(uint p_guide) {
    return gbuffer_decode_normal(vec2(float((p_guide >> 16u) & 0xFFu), float(p_guide >> 24u)) * (1.0 / 255.0));
}

float16_t gi_normal_weight(float16_t p_cos, bool p_specular) {
    const float16_t c2 = p_cos * p_cos;
    const float16_t c4 = c2 * c2;
    const float16_t c8 = c4 * c4;
    if (!p_specular) return c8;
    const float16_t c16 = c8 * c8;
    return c16 * c16;
}

vec4 gi_blur(uint p_history, uint p_guide, ivec2 p_pixel, ivec2 p_full, bool p_specular, float p_roughness) {
    const vec4 center = texelFetch(u_textures[nonuniformEXT(p_history)], p_pixel, 0);
    if (center.a <= 0.0 || center.a >= GI_BLUR_SETTLED) return center;
    const uint g0 = texelFetch(u_utextures[nonuniformEXT(p_guide)], p_pixel, 0).x;
    const float depth = gi_guide_depth(g0);
    if (depth == SS_DEPTH_SKY) return center;
    const f16vec3 n = f16vec3(gi_guide_normal(g0));
    const int stride = center.a < GI_BLUR_YOUNG ? 2 : 1;
    const float16_t spread = p_specular ? float16_t(clamp(p_roughness / GI_BLUR_SPEC_ROUGH_FULL, 0.0, 1.0)) : float16_t(1.0);
    const float inv_depth = -1.0 / (depth * GI_BLUR_DEPTH_SIGMA);
    const ivec2 offsets[4] = ivec2[4](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1));
    vec3 sum = center.rgb;
    float wsum = 1.0;
    for (int k = 0; k < 4; k++) {
        const ivec2 t = p_pixel + offsets[k] * stride;
        if (any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, p_full))) continue;
        const uint g = texelFetch(u_utextures[nonuniformEXT(p_guide)], t, 0).x;
        if (g == 0u) continue;
        const vec4 h = texelFetch(u_textures[nonuniformEXT(p_history)], t, 0);
        if (h.a <= 0.0) continue;
        const float16_t wd = float16_t(exp(abs(gi_guide_depth(g) - depth) * inv_depth));
        const float16_t wn = gi_normal_weight(max(dot(f16vec3(gi_guide_normal(g)), n), float16_t(0.0)), p_specular);
        const float w = float(float16_t(0.5) * spread * wd * wn);
        sum += h.rgb * w;
        wsum += w;
    }
    return vec4(sum / wsum, center.a);
}

#endif
