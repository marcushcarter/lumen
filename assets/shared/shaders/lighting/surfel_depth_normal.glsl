#ifndef SURFEL_DEPTH_NORMAL_GLSL
#define SURFEL_DEPTH_NORMAL_GLSL

vec3 surfel_depth_position(uint p_depth_index, mat4 p_inv_view_proj, ivec2 p_pixel, uvec2 p_size, out bool r_valid) {
    const ivec2 c = clamp(p_pixel, ivec2(0), ivec2(p_size) - 1);
    const float depth = texelFetch(u_textures[nonuniformEXT(p_depth_index)], c, 0).r;
    r_valid = depth != 0.0;
    return surfel_pixel_position(p_inv_view_proj, uvec2(c), p_size, depth);
}

vec3 surfel_depth_normal(uint p_depth_index, mat4 p_inv_view_proj, vec3 p_eye, uvec2 p_pixel, uvec2 p_size, vec3 p_position, vec3 p_fallback) {
    const ivec2 p = ivec2(p_pixel);
    bool v0, v1, v2, v3;
    const vec3 px0 = surfel_depth_position(p_depth_index, p_inv_view_proj, p + ivec2(1, 0), p_size, v0);
    const vec3 px1 = surfel_depth_position(p_depth_index, p_inv_view_proj, p - ivec2(1, 0), p_size, v1);
    const vec3 py0 = surfel_depth_position(p_depth_index, p_inv_view_proj, p + ivec2(0, 1), p_size, v2);
    const vec3 py1 = surfel_depth_position(p_depth_index, p_inv_view_proj, p - ivec2(0, 1), p_size, v3);
    const vec3 dx0 = px0 - p_position;
    const vec3 dx1 = p_position - px1;
    const vec3 dy0 = py0 - p_position;
    const vec3 dy1 = p_position - py1;
    const bool use_x0 = v0 && (!v1 || dot(dx0, dx0) < dot(dx1, dx1));
    const bool use_y0 = v2 && (!v3 || dot(dy0, dy0) < dot(dy1, dy1));
    if ((!v0 && !v1) || (!v2 && !v3)) return p_fallback;
    vec3 n = cross(use_x0 ? dx0 : dx1, use_y0 ? dy0 : dy1);
    const float len = length(n);
    if (len < 1e-12) return p_fallback;
    n /= len;
    return dot(n, p_eye - p_position) < 0.0 ? -n : n;
}

bool surfel_depth_occluded(uint p_depth_index, mat4 p_view_proj, mat4 p_inv_view_proj, vec3 p_eye, uvec2 p_size, vec3 p_a, vec3 p_b) {
    const float span = distance(p_a, p_b);
    const vec3 m = (p_a + p_b) * 0.5;
    const vec4 clip = p_view_proj * vec4(m, 1.0);
    if (clip.w <= 0.0) return false;
    const vec2 ndc = clip.xy / clip.w;
    const vec2 uv = ndc * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return false;
    const float depth = texelFetch(u_textures[nonuniformEXT(p_depth_index)], ivec2(min(uvec2(uv * vec2(p_size)), p_size - 1u)), 0).r;
    if (depth == 0.0) return false;
    const vec4 h = p_inv_view_proj * vec4(ndc, depth, 1.0);
    const float d = distance(p_eye, m);
    const float tolerance = max(0.05, d * 0.02);
    const float scene = distance(p_eye, h.xyz / h.w);
    return scene < d - tolerance && scene > d - span - tolerance;
}

#endif
