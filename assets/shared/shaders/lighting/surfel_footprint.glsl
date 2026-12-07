#ifndef SURFEL_FOOTPRINT_GLSL
#define SURFEL_FOOTPRINT_GLSL

uint surfel_footprint(CameraBuffer p_camera, uint p_depth_index, uvec2 p_size, uint p_tiles_x, uint p_tiles_y, vec3 p_position, float p_radius, vec3 p_normal) {
    const vec3 center_ws = p_position;
    const float radius = p_radius;
    const vec4 clip = p_camera.curr_view_proj * vec4(center_ws, 1.0);
    if (clip.w <= p_camera.near_z) return SURFEL_NONE;
    const vec2 center = (clip.xy / clip.w * 0.5 + 0.5) * vec2(p_size);
    const float radius_px = radius / (clip.w * p_camera.tan_half_fov_y) * 0.5 * float(p_size.y) + 1.0;
    vec2 box_lo = center - radius_px;
    vec2 box_hi = center + radius_px;
    const vec3 n = p_normal;
    const vec3 extent = radius * sqrt(max(1.0 - n * n, vec3(0.0)));
    vec2 disc_lo = vec2(1e30);
    vec2 disc_hi = vec2(-1e30);
    bool disc_ok = true;
    for (uint k = 0u; k < 8u; k++) {
        const vec3 corner = center_ws + extent * vec3((k & 1u) != 0u ? 1.0 : -1.0, (k & 2u) != 0u ? 1.0 : -1.0, (k & 4u) != 0u ? 1.0 : -1.0);
        const vec4 c = p_camera.curr_view_proj * vec4(corner, 1.0);
        if (c.w <= p_camera.near_z) {
            disc_ok = false;
            break;
        }
        const vec2 px = (c.xy / c.w * 0.5 + 0.5) * vec2(p_size);
        disc_lo = min(disc_lo, px);
        disc_hi = max(disc_hi, px);
    }
    if (disc_ok) {
        box_lo = disc_lo - 1.0;
        box_hi = disc_hi + 1.0;
    }
    if (any(lessThan(box_hi, vec2(0.0))) || any(greaterThan(box_lo, vec2(p_size)))) return SURFEL_NONE;

    const vec3 eye = p_camera.position.xyz;
    const float surfel_distance = distance(center_ws, eye) - radius;
    bool occluded = true;
    bool tested = false;
    for (uint k = 0u; k < 9u && occluded; k++) {
        const vec2 f = vec2(float(k % 3u), float(k / 3u)) * 0.5;
        const vec2 sp = mix(box_lo, box_hi, vec2(0.15) + f * 0.7);
        if (any(lessThan(sp, vec2(0.0))) || any(greaterThanEqual(sp, vec2(p_size)))) continue;
        tested = true;
        const uvec2 p = uvec2(sp);
        const float depth = texelFetch(u_textures[nonuniformEXT(p_depth_index)], ivec2(p), 0).r;
        if (depth == 0.0 || distance(surfel_pixel_position(p_camera.inv_view_proj, p, p_size, depth), eye) >= surfel_distance) occluded = false;
    }
    if (occluded && tested) return SURFEL_NONE;

    const ivec2 last = ivec2(p_tiles_x, p_tiles_y) - 1;
    const ivec2 lo = clamp(ivec2(floor(box_lo / float(SURFEL_TILE))), ivec2(0), last);
    const ivec2 hi = clamp(ivec2(floor(box_hi / float(SURFEL_TILE))), ivec2(0), last);

    return uint(lo.x) | (uint(lo.y) << 8u) | (uint(hi.x) << 16u) | (uint(hi.y) << 24u);
}

#endif
