#ifndef GI_COMMON_GLSL
#define GI_COMMON_GLSL

const float GI_GUIDE_LEVELS = 1023.0;
const float GI_GUIDE_STRIDE = 1024.0;

uint gi_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

float gi_luminance(vec3 p_rgb) {
    return dot(p_rgb, vec3(0.2126, 0.7152, 0.0722));
}

bool gi_finite(vec4 p_v) {
    return !any(isnan(p_v)) && !any(isinf(p_v));
}

vec3 gi_pixel_position(mat4 p_inv_view_proj, uvec2 p_pixel, uvec2 p_size, float p_depth) {
    const vec2 ndc = (vec2(p_pixel) + 0.5) / vec2(p_size) * 2.0 - 1.0;
    const vec4 h = p_inv_view_proj * vec4(ndc, p_depth, 1.0);
    return h.xyz / h.w;
}

const float GI_DEPTH_TOLERANCE = 0.05;
const float GI_DEPTH_TOLERANCE_MIN = 0.02;

float gi_depth_gap(mat4 p_curr_view_proj, mat4 p_prev_view_proj, vec3 p_curr, vec3 p_prev) {
    const float dc = (p_curr_view_proj * vec4(p_curr, 1.0)).w;
    const float dp = (p_prev_view_proj * vec4(p_prev, 1.0)).w;
    return abs(dp - dc) / (dc * GI_DEPTH_TOLERANCE + GI_DEPTH_TOLERANCE_MIN);
}

float gi_guide_pack(vec2 p_encoded) {
    const vec2 q = round(clamp(p_encoded, 0.0, 1.0) * GI_GUIDE_LEVELS);
    return 1.0 + q.x * GI_GUIDE_STRIDE + q.y;
}

vec3 gi_guide_normal(float p_w) {
    const float v = p_w - 1.0;
    const float qx = floor(v / GI_GUIDE_STRIDE);
    return gbuffer_decode_normal(vec2(qx, v - qx * GI_GUIDE_STRIDE) / GI_GUIDE_LEVELS);
}

#endif
