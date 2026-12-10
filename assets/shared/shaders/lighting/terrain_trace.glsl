#ifndef TERRAIN_TRACE_GLSL
#define TERRAIN_TRACE_GLSL

#include "common/terrain.glsl"

const float TERRAIN_TRACE_TILE = float(TERRAIN_TILE_QUADS);
const uint TERRAIN_TRACE_LEAVES = 32u;
const float TERRAIN_TRACE_LEAF = float(TERRAIN_TILE_QUADS / TERRAIN_TRACE_LEAVES);
const uint TERRAIN_TRACE_SAMPLES = 8u;
const uint TERRAIN_TRACE_BISECT = 6u;
const float TERRAIN_TRACE_PAD = 0.05;
const float TERRAIN_TRACE_FAR = 3.0e38;

vec2 terrain_trace_range(TerrainBuffer p_t, uint p_node) {
    const uint w = p_t.bounds.data[p_node];
    const float base = p_t.origin_spacing.y + p_t.height_min;
    return vec2(base + float(w & 0xFFFFu) * p_t.height_scale - TERRAIN_TRACE_PAD, base + float(w >> 16u) * p_t.height_scale + TERRAIN_TRACE_PAD);
}

float terrain_trace_exit(vec2 p_so, vec2 p_sd, vec2 p_cell, float p_size) {
    float t = TERRAIN_TRACE_FAR;
    if (p_sd.x > 0.0) t = min(t, ((p_cell.x + 1.0) * p_size - p_so.x) / p_sd.x);
    else if (p_sd.x < 0.0) t = min(t, (p_cell.x * p_size - p_so.x) / p_sd.x);
    if (p_sd.y > 0.0) t = min(t, ((p_cell.y + 1.0) * p_size - p_so.y) / p_sd.y);
    else if (p_sd.y < 0.0) t = min(t, (p_cell.y * p_size - p_so.y) / p_sd.y);
    return t;
}

bool terrain_trace_overlap(vec3 p_o, vec3 p_d, float p_a, float p_b, vec2 p_range) {
    const float ya = p_o.y + p_d.y * p_a;
    const float yb = p_o.y + p_d.y * p_b;
    return min(ya, yb) <= p_range.y && max(ya, yb) >= p_range.x;
}

float terrain_trace_gap(TerrainBuffer p_t, uint p_tile, uint p_level, vec3 p_o, vec3 p_d, vec2 p_so, vec2 p_sd, float p_at) {
    return p_o.y + p_d.y * p_at - (p_t.origin_spacing.y + terrain_level_height(p_t, p_tile, p_level, p_so + p_sd * p_at));
}

bool terrain_trace_leaf(TerrainBuffer p_t, uint p_tile, uint p_level, vec3 p_o, vec3 p_d, vec2 p_so, vec2 p_sd, float p_a, float p_b, out float r_t) {
    const float step = float(1u << p_level);
    const uint count = clamp(uint(ceil((p_b - p_a) * length(p_sd) / (step * 0.5))), 1u, TERRAIN_TRACE_SAMPLES);
    float prev_t = p_a;
    float prev = terrain_trace_gap(p_t, p_tile, p_level, p_o, p_d, p_so, p_sd, p_a);
    for (uint i = 1u; i <= count; i++) {
        const float t = mix(p_a, p_b, float(i) / float(count));
        const float gap = terrain_trace_gap(p_t, p_tile, p_level, p_o, p_d, p_so, p_sd, t);
        if (prev >= 0.0 && gap < 0.0) {
            float lo = prev_t;
            float hi = t;
            for (uint k = 0u; k < TERRAIN_TRACE_BISECT; k++) {
                const float mid = 0.5 * (lo + hi);
                if (terrain_trace_gap(p_t, p_tile, p_level, p_o, p_d, p_so, p_sd, mid) >= 0.0) lo = mid;
                else hi = mid;
            }
            r_t = 0.5 * (lo + hi);
            return true;
        }
        prev = gap;
        prev_t = t;
    }
    return false;
}

bool terrain_trace_tile(TerrainBuffer p_t, uint p_tile, uvec2 p_tile_xy, vec3 p_o, vec3 p_d, vec2 p_so, vec2 p_sd, float p_a, float p_b, out float r_t) {
    const uint lod = p_t.tile_table.data[p_tile].lod;
    const uint level = lod == TERRAIN_LOD_NONE ? TERRAIN_COARSE_LEVEL : lod;
    const vec2 tile_origin = vec2(p_tile_xy) * TERRAIN_TRACE_TILE;
    const vec2 lo = p_so - tile_origin;
    const uint leaf_base = p_t.tiles_x * p_t.tiles_y + p_tile * TERRAIN_TRACE_LEAVES * TERRAIN_TRACE_LEAVES;
    float t = p_a;
    for (uint guard = 0u; guard < 2u * TERRAIN_TRACE_LEAVES + 2u && t < p_b; guard++) {
        const vec2 s = lo + p_sd * mix(t, p_b, 1e-4);
        const vec2 cell = clamp(floor(s / TERRAIN_TRACE_LEAF), vec2(0.0), vec2(float(TERRAIN_TRACE_LEAVES - 1u)));
        const float exit = max(min(p_b, terrain_trace_exit(lo, p_sd, cell, TERRAIN_TRACE_LEAF)), t);
        const uint node = leaf_base + uint(cell.y) * TERRAIN_TRACE_LEAVES + uint(cell.x);
        if (terrain_trace_overlap(p_o, p_d, t, exit, terrain_trace_range(p_t, node))) {
            if (terrain_trace_leaf(p_t, p_tile, level, p_o, p_d, p_so, p_sd, t, exit, r_t)) return true;
        }
        if (exit >= p_b) break;
        t = exit;
    }
    return false;
}

bool terrain_trace(TerrainBuffer p_t, vec3 p_o, vec3 p_d, float p_tmax, out float r_t) {
    r_t = p_tmax;
    if (p_t.height_scale <= 0.0) return false;
    const vec3 origin = p_t.origin_spacing.xyz;
    const float spacing = p_t.origin_spacing.w;
    const vec2 extent = vec2(p_t.samples_x - 1u, p_t.samples_y - 1u);
    const vec3 box_lo = vec3(origin.x, origin.y + p_t.height_min, origin.z);
    const vec3 box_hi = vec3(origin.x + extent.x * spacing, origin.y + p_t.height_min + 65535.0 * p_t.height_scale, origin.z + extent.y * spacing);
    const vec3 inv = 1.0 / p_d;
    const vec3 ta = (box_lo - p_o) * inv;
    const vec3 tb = (box_hi - p_o) * inv;
    const vec3 tn = min(ta, tb);
    const vec3 tf = max(ta, tb);
    const float t0 = max(max(tn.x, max(tn.y, tn.z)), 0.0);
    const float t1 = min(min(tf.x, min(tf.y, tf.z)), p_tmax);
    if (t0 > t1) return false;

    const vec2 so = (p_o.xz - origin.xz) / spacing;
    const vec2 sd = p_d.xz / spacing;
    const vec2 tiles = vec2(p_t.tiles_x, p_t.tiles_y);
    float t = t0;
    for (uint guard = 0u; guard < p_t.tiles_x + p_t.tiles_y + 2u && t < t1; guard++) {
        const vec2 s = so + sd * mix(t, t1, 1e-4);
        const vec2 cell = clamp(floor(s / TERRAIN_TRACE_TILE), vec2(0.0), tiles - 1.0);
        const float exit = max(min(t1, terrain_trace_exit(so, sd, cell, TERRAIN_TRACE_TILE)), t);
        const uint tile = uint(cell.y) * p_t.tiles_x + uint(cell.x);
        if (terrain_trace_overlap(p_o, p_d, t, exit, terrain_trace_range(p_t, tile))) {
            if (terrain_trace_tile(p_t, tile, uvec2(cell), p_o, p_d, so, sd, t, exit, r_t)) return true;
        }
        if (exit >= t1) break;
        t = exit;
    }
    r_t = p_tmax;
    return false;
}

#endif
