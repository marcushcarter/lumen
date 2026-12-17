#ifndef SS_COMMON_GLSL
#define SS_COMMON_GLSL

#include "common/gi_params.glsl"

const uint SS_NONE = 0xFFFFFFFFu;
const float SS_TRACE_FIRST_PIXELS = 0.5;
const float SS_DEPTH_SKY = 0.0;
const vec3 SS_LUMA = vec3(0.2126, 0.7152, 0.0722);
const float SS_PI = 3.14159265359;
const float SS_EDGE_PIXELS = 2.0;

const int SS_TRACE_MISS = 0;
const int SS_TRACE_HIT = 1;
const int SS_TRACE_OFFSCREEN = 2;

const uint GI_TILE_CELLS = 16u;

const uint GI_CELL_ORDER[16] = uint[16](0u, 10u, 2u, 8u, 5u, 15u, 7u, 13u, 1u, 11u, 3u, 9u, 4u, 14u, 6u, 12u);

float ss_linear_depth(float p_raw, float p_near, float p_far) {
    return p_raw == 0.0 ? SS_DEPTH_SKY : p_near * p_far / (p_raw * (p_far - p_near) + p_near);
}

vec3 ss_camera_forward(mat4 p_inv_view_proj, vec3 p_camera) {
    const vec4 c = p_inv_view_proj * vec4(0.0, 0.0, 0.5, 1.0);
    return normalize(c.xyz / c.w - p_camera);
}

vec3 ss_world_position(mat4 p_inv_view_proj, vec3 p_camera, vec3 p_forward, ivec2 p_pixel, float p_linear, ivec2 p_full) {
    const vec2 ndc = (vec2(p_pixel) + 0.5) * (2.0 / vec2(p_full)) - 1.0;
    const vec4 h = p_inv_view_proj * vec4(ndc, 0.5, 1.0);
    const vec3 dir = normalize(h.xyz / h.w - p_camera);
    return p_camera + dir * (p_linear / max(dot(dir, p_forward), 1e-4));
}

ivec2 gi_cell_pixel(ivec2 p_tile, uint p_cell, ivec2 p_full) {
    return min(p_tile * GI_TILE + ivec2(p_cell & 3u, p_cell >> 2u), p_full - 1);
}

layout(constant_id = 40) const int GI_DIFFUSE_TILE = 4;
const uint GI_DENSE_ORDER[4] = uint[4](0u, 3u, 1u, 2u);

uint gi_tile_cell(ivec2 p_tile, uint p_frame) {
    return GI_CELL_ORDER[(p_frame + (uint(p_tile.x) * 73856093u ^ uint(p_tile.y) * 19349663u)) & 15u];
}

ivec2 gi_tile_pixel(ivec2 p_tile, uint p_frame, ivec2 p_full) {
    return gi_cell_pixel(p_tile, gi_tile_cell(p_tile, p_frame), p_full);
}

ivec2 gi_diffuse_pixel(ivec2 p_tile, uint p_frame, ivec2 p_full) {
    if (GI_DIFFUSE_TILE == GI_TILE) return gi_tile_pixel(p_tile, p_frame, p_full);
    const uint c = GI_DENSE_ORDER[(p_frame + (uint(p_tile.x) * 73856093u ^ uint(p_tile.y) * 19349663u)) & 3u];
    return min(p_tile * GI_DIFFUSE_TILE + ivec2(c & 1u, c >> 1u), p_full - 1);
}

const int GI_NEAR_BLOCK = 2;
const float GI_NEAR_DISTANCE = 1.5;

ivec2 gi_near_pixel(ivec2 p_block, uint p_frame, ivec2 p_full) {
    const uint c = (p_frame + (uint(p_block.x) * 73856093u ^ uint(p_block.y) * 19349663u)) & 3u;
    return min(p_block * GI_NEAR_BLOCK + ivec2(c & 1u, c >> 1u), p_full - 1);
}

ivec2 gi_masked_pixel(ivec2 p_tile, uint p_mask, uint p_frame, ivec2 p_full) {
    uint k = (p_frame + (uint(p_tile.x) * 73856093u ^ uint(p_tile.y) * 19349663u)) % uint(bitCount(p_mask));
    uint bits = p_mask;
    for (uint i = 0u; i < k; i++) bits &= bits - 1u;
    return gi_cell_pixel(p_tile, uint(findLSB(bits)), p_full);
}

bool ss_finite(vec4 p_v) {
    return !any(isnan(p_v)) && !any(isinf(p_v));
}

bool ss_inside(vec2 p_uv, ivec2 p_full) {
    const vec2 px = p_uv * vec2(p_full);
    return all(greaterThanEqual(px, vec2(SS_EDGE_PIXELS))) && all(lessThan(px, vec2(p_full) - SS_EDGE_PIXELS));
}

vec3 ss_clamp_luminance(vec3 p_radiance, float p_max) {
    if (any(isnan(p_radiance)) || any(isinf(p_radiance))) return vec3(0.0);
    const vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, SS_LUMA);
    return l > p_max ? r * (p_max / l) : r;
}

uint ss_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

float ss_ign(vec2 p_pixel) {
    return fract(52.9829189 * fract(dot(p_pixel, vec2(0.06711056, 0.00583715))));
}

vec2 ss_random(ivec2 p_pixel, uint p_frame, uint p_salt) {
    const float f = float(p_frame & 63u);
    const vec2 salt = vec2(float(p_salt) * 17.0, float(p_salt) * 31.0);
    const float a = ss_ign(vec2(p_pixel) + salt + 5.588238 * f);
    const float b = ss_ign(vec2(p_pixel.yx) + salt.yx + 5.588238 * f + vec2(13.0, 7.0));
    return fract(vec2(a, b) + vec2(0.7548776662, 0.5698402910) * f);
}

vec3 ss_tangent_to_world(vec3 p_n, vec3 p_local) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * p_local.x + b * p_local.y + p_n * p_local.z);
}

vec3 ss_cosine_direction(vec3 p_n, vec2 p_u) {
    const float r = sqrt(p_u.x);
    const float phi = 2.0 * SS_PI * p_u.y;
    return ss_tangent_to_world(p_n, vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - p_u.x, 0.0))));
}

vec4 ss_clip_to_near(vec4 p_start, vec4 p_end, float p_near) {
    if (p_end.w >= p_near) return p_end;
    const float k = (p_start.w - p_near) / max(p_start.w - p_end.w, 1e-6);
    return mix(p_start, p_end, k);
}

int ss_trace(mat4 p_view_proj, float p_near, float p_far, uint p_depth_index, ivec2 p_full, vec3 p_origin, vec3 p_dir, float p_max_t, uint p_steps, float p_exponent, float p_thickness, float p_jitter, out vec2 r_uv, out float r_free_t, out bool r_clear) {
    r_uv = vec2(-1.0);
    r_free_t = 0.0;
    r_clear = true;
    const vec4 cs = p_view_proj * vec4(p_origin, 1.0);
    if (cs.w <= p_near) return SS_TRACE_OFFSCREEN;
    const vec4 ce_raw = p_view_proj * vec4(p_origin + p_dir * p_max_t, 1.0);
    const vec4 ce = ss_clip_to_near(cs, ce_raw, p_near * 1.01);
    const float t_end = ce_raw.w >= p_near * 1.01 ? p_max_t : p_max_t * (cs.w - p_near * 1.01) / max(cs.w - ce_raw.w, 1e-6);
    const vec2 s0 = cs.xy / cs.w * 0.5 + 0.5;
    vec2 s1 = ce.xy / ce.w * 0.5 + 0.5;
    const vec2 ds = s1 - s0;
    float u_exit = 1.0;
    if (ds.x > 0.0) u_exit = min(u_exit, (1.0 - s0.x) / ds.x);
    if (ds.x < 0.0) u_exit = min(u_exit, -s0.x / ds.x);
    if (ds.y > 0.0) u_exit = min(u_exit, (1.0 - s0.y) / ds.y);
    if (ds.y < 0.0) u_exit = min(u_exit, -s0.y / ds.y);
    u_exit = clamp(u_exit, 0.0, 1.0);
    const float k_exit = u_exit * cs.w / max((1.0 - u_exit) * ce.w + u_exit * cs.w, 1e-6);
    const vec4 ce_clip = mix(cs, ce, k_exit);
    const float t_clip = t_end * k_exit;
    s1 = s0 + ds * u_exit;
    const float pixels = length((s1 - s0) * vec2(p_full));
    if (pixels < 1.0) return SS_TRACE_MISS;
    const float k_min = min(SS_TRACE_FIRST_PIXELS / pixels, 0.5);
    float prev_k = k_min;
    float free_k = 0.0;
    bool clear = true;
    bool prev_front = true;
    for (uint i = 0u; i < p_steps; i++) {
        const float k = k_min + (1.0 - k_min) * pow((float(i) + p_jitter) / float(p_steps), p_exponent);
        const vec4 c = mix(cs, ce_clip, k);
        const vec2 uv = c.xy / c.w * 0.5 + 0.5;
        if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) {
            r_free_t = free_k * t_clip;
            return SS_TRACE_OFFSCREEN;
        }
        const float raw = texelFetch(u_textures[nonuniformEXT(p_depth_index)], ivec2(uv * vec2(p_full)), 0).r;
        const bool front = raw == 0.0 || c.w <= ss_linear_depth(raw, p_near, p_far);
        const bool clear_before = clear;
        clear = clear && front;
        if (clear) free_k = k;
        if (!front && prev_front) {
            float lo = prev_k;
            float hi = k;
            for (int r = 0; r < 6; r++) {
                const float mid = 0.5 * (lo + hi);
                const vec4 cm = mix(cs, ce_clip, mid);
                const vec2 uvm = clamp(cm.xy / cm.w * 0.5 + 0.5, vec2(0.0), vec2(0.9999));
                const float rm = texelFetch(u_textures[nonuniformEXT(p_depth_index)], ivec2(uvm * vec2(p_full)), 0).r;
                if (rm != 0.0 && cm.w > ss_linear_depth(rm, p_near, p_far)) hi = mid;
                else lo = mid;
            }
            const vec4 ch = mix(cs, ce_clip, hi);
            const vec4 cl = mix(cs, ce_clip, lo);
            const vec2 uvh = clamp(ch.xy / ch.w * 0.5 + 0.5, vec2(0.0), vec2(0.9999));
            const float rh = texelFetch(u_textures[nonuniformEXT(p_depth_index)], ivec2(uvh * vec2(p_full)), 0).r;
            if (rh != 0.0) {
                const float scene = ss_linear_depth(rh, p_near, p_far);
                const float start_slack = i == 0u ? abs(ch.w - cs.w) : 0.0;
                if (ch.w - scene <= abs(ch.w - cl.w) + p_thickness * max(scene, 1.0) + start_slack) {
                    r_uv = uvh;
                    r_free_t = free_k * t_clip;
                    r_clear = clear_before;
                    return SS_TRACE_HIT;
                }
            }
        }
        prev_front = front;
        prev_k = k;
    }
    r_free_t = free_k * t_clip;
    return SS_TRACE_MISS;
}

#endif
