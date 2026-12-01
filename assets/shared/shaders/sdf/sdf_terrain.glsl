#ifndef SDF_TERRAIN_GLSL
#define SDF_TERRAIN_GLSL

#include "common/terrain.glsl"

const float SDF_TERRAIN_SLOPE_SCALE = 0.7;

bool sdf_terrain_present(TerrainBuffer p_terrain) {
    return !all(equal(uvec2(p_terrain), uvec2(0u))) && p_terrain.height_scale > 0.0;
}

bool sdf_terrain_height(TerrainBuffer p_terrain, vec3 p_world, out float r_height) {
    r_height = 0.0;
    if (!sdf_terrain_present(p_terrain)) return false;
    const float spacing = p_terrain.origin_spacing.w;
    const vec2 s = (p_world.xz - p_terrain.origin_spacing.xz) / spacing;
    if (any(lessThan(s, vec2(0.0))) || s.x > float(p_terrain.samples_x - 1u) || s.y > float(p_terrain.samples_y - 1u)) return false;
    float step;
    r_height = p_terrain.origin_spacing.y + terrain_height(p_terrain, s, step);
    return true;
}

float sdf_terrain_distance(TerrainBuffer p_terrain, vec3 p_world) {
    float h;
    if (!sdf_terrain_height(p_terrain, p_world, h)) return 3.4e38;
    return (p_world.y - h) * SDF_TERRAIN_SLOPE_SCALE;
}

#endif
