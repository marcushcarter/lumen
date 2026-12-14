#ifndef CONTACT_SHADOW_GLSL
#define CONTACT_SHADOW_GLSL

const uint CONTACT_STEPS = 12u;
const float CONTACT_LENGTH = 0.3;
const float CONTACT_LENGTH_SLOPE = 0.004;
const float CONTACT_LENGTH_MAX = 1.0;
const float CONTACT_THICKNESS = 0.02;
const float CONTACT_OFFSET = 0.01;
const float CONTACT_PIXEL_BIAS = 1.5;
const float CONTACT_PIXEL_THICKNESS = 2.0;
const float CONTACT_MIN_N_DOT_V = 0.15;
const float CONTACT_FADE_START = 25.0;
const float CONTACT_FADE_END = 40.0;

float contact_shadow_trace(CameraBuffer p_camera, uint p_depth_index, ivec2 p_size, uint p_frame, ivec2 p_pixel, vec3 p_world, vec3 p_n, vec3 p_l) {
    const float d = distance(p_camera.position.xyz, p_world);
    if (d >= CONTACT_FADE_END) return 1.0;
    const vec3 v = (p_camera.position.xyz - p_world) / max(d, 1e-4);
    const float pixel = d * 2.0 * p_camera.tan_half_fov_y / float(p_size.y);
    const float grazing = max(abs(dot(p_n, v)), CONTACT_MIN_N_DOT_V);
    const float bias = CONTACT_OFFSET + pixel * CONTACT_PIXEL_BIAS / grazing;
    const float thickness = CONTACT_THICKNESS + pixel * CONTACT_PIXEL_THICKNESS;
    const float len = min(CONTACT_LENGTH + d * CONTACT_LENGTH_SLOPE, CONTACT_LENGTH_MAX);
    const float jitter = fract(52.9829189 * fract(dot(vec2(p_pixel) + float(p_frame & 63u) * 5.588238, vec2(0.06711056, 0.00583715))));
    vec2 uv;
    float free_t;
    bool clear;
    const int r = ss_trace(p_camera.curr_view_proj, p_camera.near_z, p_camera.far_z, p_depth_index, p_size, p_world + p_n * bias, p_l, len, CONTACT_STEPS, 1.0, thickness, jitter, uv, free_t, clear);
    if (r != SS_TRACE_HIT) return 1.0;
    return smoothstep(CONTACT_FADE_START, CONTACT_FADE_END, d);
}

#endif
