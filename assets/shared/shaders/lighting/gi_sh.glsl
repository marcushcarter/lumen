#ifndef GI_SH_GLSL
#define GI_SH_GLSL

const float GI_SH_Y0 = 0.282095;
const float GI_SH_Y1 = 0.488603;
const float GI_SH_PI = 3.14159265359;
const float GI_SH_COS_MIN = 0.1;
const float GI_SH_CHROMA_MAX = 4.0;

struct GiSh {
    vec4 y;
    vec4 c;
};

vec3 gi_rgb_to_ycocg(vec3 p_c) {
    return vec3(dot(p_c, vec3(0.25, 0.5, 0.25)), dot(p_c, vec3(0.5, 0.0, -0.5)), dot(p_c, vec3(-0.25, 0.5, -0.25)));
}

vec3 gi_ycocg_to_rgb(vec3 p_c) {
    return max(vec3(p_c.x + p_c.y - p_c.z, p_c.x + p_c.z, p_c.x - p_c.y - p_c.z), vec3(0.0));
}

GiSh gi_sh_zero() {
    return GiSh(vec4(0.0), vec4(0.0));
}

GiSh gi_sh_sample(vec3 p_irradiance, float p_cos, vec3 p_dir) {
    const vec3 ycocg = gi_rgb_to_ycocg(p_irradiance);
    const float radiance = ycocg.x * GI_SH_PI / max(p_cos, GI_SH_COS_MIN);
    return GiSh(vec4(radiance * GI_SH_Y0, radiance * GI_SH_Y1 * p_dir), vec4(ycocg.yz, ycocg.x, 0.0));
}

GiSh gi_sh_hemisphere(vec3 p_irradiance, vec3 p_n) {
    const vec3 ycocg = gi_rgb_to_ycocg(p_irradiance);
    return GiSh(vec4(ycocg.x * 2.0 * GI_SH_PI * GI_SH_Y0, ycocg.x * GI_SH_PI * GI_SH_Y1 * p_n), vec4(ycocg.yz, ycocg.x, 0.0));
}

GiSh gi_sh_add(GiSh p_a, GiSh p_b, float p_w) {
    return GiSh(p_a.y + p_b.y * p_w, vec4(p_a.c.xyz + p_b.c.xyz * p_w, p_a.c.w));
}

GiSh gi_sh_scale(GiSh p_a, float p_s) {
    return GiSh(p_a.y * p_s, vec4(p_a.c.xyz * p_s, p_a.c.w));
}

GiSh gi_sh_mix(GiSh p_a, GiSh p_b, float p_t) {
    return GiSh(mix(p_a.y, p_b.y, p_t), vec4(mix(p_a.c.xyz, p_b.c.xyz, p_t), p_a.c.w));
}

vec3 gi_sh_resolve(GiSh p_sh, vec3 p_n) {
    const float y = max(p_sh.y.x * GI_SH_Y0 + (2.0 / 3.0) * GI_SH_Y1 * dot(p_sh.y.yzw, p_n), 0.0);
    const float s = p_sh.c.z > 1e-6 ? min(y / p_sh.c.z, GI_SH_CHROMA_MAX) : 1.0;
    return gi_ycocg_to_rgb(vec3(y, p_sh.c.xy * s));
}

uvec4 gi_sh_pack(GiSh p_sh) {
    return uvec4(packHalf2x16(p_sh.y.xy), packHalf2x16(p_sh.y.zw), packHalf2x16(p_sh.c.xy), packHalf2x16(p_sh.c.zw));
}

GiSh gi_sh_unpack(uvec4 p_v) {
    return GiSh(vec4(unpackHalf2x16(p_v.x), unpackHalf2x16(p_v.y)), vec4(unpackHalf2x16(p_v.z), unpackHalf2x16(p_v.w)));
}

float gi_sh_frames(uvec4 p_v) {
    return unpackHalf2x16(p_v.w).y;
}

bool gi_sh_finite(GiSh p_sh) {
    return !any(isnan(p_sh.y)) && !any(isinf(p_sh.y)) && !any(isnan(p_sh.c)) && !any(isinf(p_sh.c));
}

#endif
