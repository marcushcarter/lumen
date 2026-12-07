#ifndef SURFEL_GATHER_GLSL
#define SURFEL_GATHER_GLSL

#include "lighting/surfel_common.glsl"

vec4 surfel_gather(SurfelBuffer p_surfels, SurfelIrradianceBuffer p_irradiance, SurfelTileBuffer p_tiles, uint p_tile, vec3 p_position, vec3 p_normal, uint p_max) {
    const uint count = min(surfel_tile_count(p_tiles, p_tile), p_max);
    const uint start = surfel_tile_start(p_tiles, p_tile);
    vec4 sum = vec4(0.0);
    for (uint i = 0u; i < count; i++) {
        const uint slot = start + i;
        if (slot >= SURFEL_TILE_SLOTS) break;
        const uint index = p_tiles.data[SURFEL_TILE_SLOT_BASE + slot];
        const Surfel s = p_surfels.data[index];
        if (s.normal_valid.w == 0.0) continue;
        const float w = surfel_coverage(s.position_radius, s.normal_valid.xyz, p_position, p_normal);
        if (w <= 0.0) continue;
        const vec4 e = p_irradiance.data[index];
        if (e.w <= 0.0) continue;
        sum += vec4(e.rgb * w, w);
    }
    return sum;
}

bool surfel_screen_tile(mat4 p_view_proj, float p_near, vec3 p_position, uvec2 p_size, uint p_tiles_x, uint p_tiles_y, out uint r_tile) {
    r_tile = 0u;
    const vec4 clip = p_view_proj * vec4(p_position, 1.0);
    if (clip.w <= p_near) return false;
    const vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return false;
    const uvec2 t = uvec2(uv * vec2(p_size)) / SURFEL_TILE;
    if (t.x >= p_tiles_x || t.y >= p_tiles_y) return false;
    r_tile = t.y * p_tiles_x + t.x;
    return true;
}

#endif
