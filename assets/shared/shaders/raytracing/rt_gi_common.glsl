#ifndef RT_GI_COMMON_GLSL
#define RT_GI_COMMON_GLSL

const float GI_DEPTH_SKY = 0.0;
const vec3 GI_LUMA = vec3(0.2126, 0.7152, 0.0722);
const float GI_SAME_DEPTH = 0.1;
const float GI_SAME_NORMAL = 0.85;
const float GI_LUMINANCE_MAX = 8.0;

vec3 gi_clamp_luminance(vec3 p_radiance) {
    if (any(isnan(p_radiance)) || any(isinf(p_radiance))) return vec3(0.0);
    const vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, GI_LUMA);
    return l > GI_LUMINANCE_MAX ? r * (GI_LUMINANCE_MAX / l) : r;
}

float gi_linear_depth(float p_raw, float p_near, float p_far) {
    return p_raw == 0.0 ? GI_DEPTH_SKY : p_near * p_far / (p_raw * (p_far - p_near) + p_near);
}

ivec2 gi_guide_pixel(ivec2 p_q, float p_w, ivec2 p_full) {
    const uint cell = uint(p_w + 0.5) & 15u;
    return min(p_q * 4 + ivec2(cell & 3u, cell >> 2u), p_full - 1);
}

vec3 gi_camera_forward(mat4 p_inv_view_proj, vec3 p_camera) {
    const vec4 c = p_inv_view_proj * vec4(0.0, 0.0, 0.5, 1.0);
    return normalize(c.xyz / c.w - p_camera);
}

vec3 gi_world_position_fwd(mat4 p_inv_view_proj, vec3 p_camera, vec3 p_forward, ivec2 p_pixel, float p_linear, ivec2 p_full) {
    const vec2 ndc = (vec2(p_pixel) + 0.5) * (2.0 / vec2(p_full)) - 1.0;
    const vec4 h = p_inv_view_proj * vec4(ndc, 0.5, 1.0);
    const vec3 dir = normalize(h.xyz / h.w - p_camera);
    return p_camera + dir * (p_linear / max(dot(dir, p_forward), 1e-4));
}

vec3 gi_world_position(mat4 p_inv_view_proj, vec3 p_camera, ivec2 p_pixel, float p_linear, ivec2 p_full) {
    return gi_world_position_fwd(p_inv_view_proj, p_camera, gi_camera_forward(p_inv_view_proj, p_camera), p_pixel, p_linear, p_full);
}

float gi_plane_weight(vec3 p_center, vec3 p_normal, vec3 p_tap, float p_linear, float p_tolerance) {
    const float d = abs(dot(p_normal, p_tap - p_center));
    return max(1.0 - d / (p_linear * p_tolerance), 0.0);
}

bool gi_finite(vec4 p_v) {
    return !any(isnan(p_v)) && !any(isinf(p_v));
}

#endif
