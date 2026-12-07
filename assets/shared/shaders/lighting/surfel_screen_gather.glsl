#ifndef SURFEL_SCREEN_GATHER_GLSL
#define SURFEL_SCREEN_GATHER_GLSL

#include "lighting/surfel_gather.glsl"
#include "lighting/surfel_depth_normal.glsl"

const float SURFEL_OCCLUSION_MIN = 0.5;
const float SURFEL_OCCLUSION_LIFT = 0.05;

vec4 surfel_screen_gather(CameraBuffer p_camera, uint p_depth_index, uvec2 p_size, SurfelBuffer p_surfels, SurfelIrradianceBuffer p_irradiance, SurfelTileBuffer p_tiles, uint p_tile, vec3 p_position, vec3 p_normal, bool p_skinned) {
    const uint count = surfel_tile_count(p_tiles, p_tile);
    const uint start = surfel_tile_start(p_tiles, p_tile);
    const vec3 lifted = p_position + p_normal * SURFEL_OCCLUSION_LIFT;
    vec4 sum = vec4(0.0);
    for (uint i = 0u; i < count; i++) {
        const uint slot = start + i;
        if (slot >= SURFEL_TILE_SLOTS) break;
        const uint index = p_tiles.data[SURFEL_TILE_SLOT_BASE + slot];
        const Surfel s = p_surfels.data[index];
        if (s.normal_valid.w == 0.0 || surfel_tag_skinned(s.normal_valid.w) != p_skinned) continue;
        const float w = surfel_coverage(s.position_radius, s.normal_valid.xyz, p_position, p_normal);
        if (w <= 0.0) continue;
        const vec4 e = p_irradiance.data[index];
        if (e.w <= 0.0) continue;
        if (distance(p_position, s.position_radius.xyz) > s.position_radius.w * SURFEL_OCCLUSION_MIN && surfel_depth_occluded(p_depth_index, p_camera.curr_view_proj, p_camera.inv_view_proj, p_camera.position.xyz, p_size, lifted, s.position_radius.xyz + s.normal_valid.xyz * SURFEL_OCCLUSION_LIFT)) continue;
        sum += vec4(e.rgb * w, w);
    }
    return sum;
}

#endif
