#ifndef SDF_SCENE_TRACE_GLSL
#define SDF_SCENE_TRACE_GLSL

#include "sdf/global_sdf.glsl"
#include "sdf/sdf_terrain.glsl"

const uint SCENE_ITEM_NONE = 0xFFFFFFFFu;
const uint NEAR_STEPS = 192u;
const float NEAR_HIT = 0.01;
const float NEAR_HIT_SLOPE = 0.0005;
const float NEAR_MIN_STEP = 0.005;
const float NEAR_OFFSET_MIN = 0.03;
const float TERRAIN_OFFSET = 0.05;
const float GLOBAL_OFFSET_VOXELS = 1.5;
const float ITEM_BOX_ROUNDING = 0.5;
const float ITEM_STEPS_PER_VOXEL = 8.0;
const int NEAR_EXIT = 0;
const int NEAR_HIT_RESULT = 1;
const int NEAR_BEYOND = 2;

struct SceneHit {
    vec3 position;
    vec3 normal;
    uint item;
    float offset;
};

vec3 item_local(SdfItem p_item, vec3 p_world) {
    const vec4 w = vec4(p_world, 1.0);
    return vec3(dot(p_item.world_to_local[0], w), dot(p_item.world_to_local[1], w), dot(p_item.world_to_local[2], w));
}

float item_mesh_voxel(SdfItem p_item, uvec3 p_v) {
    return float(bitfieldExtract(int(mesh_sdf_voxel(p_item.data, p_item.dims, p_v)), 0, 8)) * (1.0 / ITEM_STEPS_PER_VOXEL);
}

float item_mesh_distance(SdfItem p_item, vec3 p_local) {
    const vec3 last = vec3(p_item.dims) - 1.0;
    const vec3 g = (p_local - p_item.origin) / p_item.voxel;
    const vec3 c = clamp(g, vec3(0.0), last);
    const float outside = length(g - c) * p_item.voxel;
    const uvec3 b = uvec3(min(floor(c), last - 1.0));
    const vec3 f = c - vec3(b);
    const float d000 = item_mesh_voxel(p_item, b);
    const float d100 = item_mesh_voxel(p_item, b + uvec3(1, 0, 0));
    const float d010 = item_mesh_voxel(p_item, b + uvec3(0, 1, 0));
    const float d110 = item_mesh_voxel(p_item, b + uvec3(1, 1, 0));
    const float d001 = item_mesh_voxel(p_item, b + uvec3(0, 0, 1));
    const float d101 = item_mesh_voxel(p_item, b + uvec3(1, 0, 1));
    const float d011 = item_mesh_voxel(p_item, b + uvec3(0, 1, 1));
    const float d111 = item_mesh_voxel(p_item, b + uvec3(1, 1, 1));
    const float d = mix(mix(mix(d000, d100, f.x), mix(d010, d110, f.x), f.y), mix(mix(d001, d101, f.x), mix(d011, d111, f.x), f.y), f.z);
    return d * p_item.voxel + outside;
}

float item_box_distance(vec3 p_local, vec3 p_half) {
    const float r = min(p_half.x, min(p_half.y, p_half.z)) * ITEM_BOX_ROUNDING;
    const vec3 q = abs(p_local) - (p_half - r);
    return length(max(q, vec3(0.0))) + min(max(q.x, max(q.y, q.z)), 0.0) - r;
}

float item_distance(SdfItem p_item, vec3 p_world) {
    const vec3 local = item_local(p_item, p_world);
    if (p_item.kind == GSDF_ITEM_MESH) return item_mesh_distance(p_item, local) * p_item.scale - p_item.expand;
    return item_box_distance(local, p_item.box_half) * p_item.scale;
}

float aabb_distance(vec3 p_world, vec3 p_min, vec3 p_max) {
    return length(max(max(p_min - p_world, p_world - p_max), vec3(0.0)));
}

bool near_cell(vec3 p_world, out uint r_cell) {
    r_cell = 0u;
    const vec3 g = floor((p_world - pc.info.near_origin.xyz) / pc.info.near_origin.w);
    const float res = float(pc.info.near_res);
    if (any(lessThan(g, vec3(0.0))) || any(greaterThanEqual(g, vec3(res)))) return false;
    const uvec3 c = uvec3(g);
    r_cell = (c.z * pc.info.near_res + c.y) * pc.info.near_res + c.x;
    return true;
}

float near_distance(vec3 p_world, uint p_cell, out uint r_item) {
    float best = pc.info.near_margin;
    r_item = SCENE_ITEM_NONE;
    const uint begin = pc.info.near_offsets.data[p_cell];
    const uint end = pc.info.near_offsets.data[p_cell + 1u];
    for (uint i = begin; i < end; i++) {
        const uint index = pc.info.near_items.data[i];
        SdfItem it = pc.info.items.data[index];
        if (aabb_distance(p_world, it.bounds_min, it.bounds_max) - it.expand >= best) continue;
        const float d = item_distance(it, p_world);
        if (d < best) {
            best = d;
            r_item = index;
        }
    }
    const float dt = sdf_terrain_distance(pc.terrain, p_world);
    if (dt < best) {
        best = dt;
        r_item = GSDF_TERRAIN;
    }
    return best;
}

int near_trace(vec3 p_origin, vec3 p_dir, float p_tmax, out float r_t, out uint r_item) {
    r_item = SCENE_ITEM_NONE;
    float t = 0.0;
    for (uint i = 0u; i < NEAR_STEPS; i++) {
        const vec3 p = p_origin + p_dir * t;
        uint cell;
        if (!near_cell(p, cell)) {
            r_t = t;
            return NEAR_EXIT;
        }
        uint item;
        const float d = near_distance(p, cell, item);
        if (d < NEAR_HIT + t * NEAR_HIT_SLOPE && item != SCENE_ITEM_NONE) {
            r_t = t;
            r_item = item;
            return NEAR_HIT_RESULT;
        }
        t += max(d, NEAR_MIN_STEP);
        if (t > p_tmax) {
            r_t = t;
            return NEAR_BEYOND;
        }
    }
    r_t = t;
    return NEAR_EXIT;
}

vec3 near_normal(uint p_item, vec3 p_world) {
    if (p_item == GSDF_TERRAIN) return terrain_normal(pc.terrain, p_world);
    SdfItem it = pc.info.items.data[p_item];
    const float h = it.kind == GSDF_ITEM_MESH ? max(it.voxel * it.scale * 0.5, 0.005) : 0.005;
    const vec3 n = vec3(
        item_distance(it, p_world + vec3(h, 0.0, 0.0)) - item_distance(it, p_world - vec3(h, 0.0, 0.0)),
        item_distance(it, p_world + vec3(0.0, h, 0.0)) - item_distance(it, p_world - vec3(0.0, h, 0.0)),
        item_distance(it, p_world + vec3(0.0, 0.0, h)) - item_distance(it, p_world - vec3(0.0, 0.0, h)));
    const float len = length(n);
    return len > 1e-6 ? n / len : vec3(0.0, 1.0, 0.0);
}

float near_offset(uint p_item) {
    if (p_item == GSDF_TERRAIN) return TERRAIN_OFFSET;
    SdfItem it = pc.info.items.data[p_item];
    return it.kind == GSDF_ITEM_MESH ? max(it.voxel * it.scale, NEAR_OFFSET_MIN) : NEAR_OFFSET_MIN;
}

bool scene_trace(vec3 p_origin, vec3 p_dir, float p_tmax, out SceneHit r_hit) {
    r_hit.position = vec3(0.0);
    r_hit.normal = vec3(0.0, 1.0, 0.0);
    r_hit.item = SCENE_ITEM_NONE;
    r_hit.offset = 0.0;
    float near_t;
    uint item;
    const int near = near_trace(p_origin, p_dir, p_tmax, near_t, item);
    if (near == NEAR_HIT_RESULT) {
        r_hit.position = p_origin + p_dir * near_t;
        r_hit.normal = near_normal(item, r_hit.position);
        r_hit.item = item;
        r_hit.offset = near_offset(item);
        return true;
    }
    if (near == NEAR_BEYOND || near_t >= p_tmax) return false;
    const vec3 start = p_origin + p_dir * near_t;
    float t;
    uint level;
    if (!gsdf_trace(pc.sdf, pc.info, start, p_dir, p_tmax - near_t, t, level)) return false;
    r_hit.position = start + p_dir * t;
    r_hit.normal = gsdf_normal(pc.sdf, pc.info, level, r_hit.position);
    r_hit.item = gsdf_item_at(pc.sdf, pc.info, level, r_hit.position);
    r_hit.offset = pc.info.level[level].w * GLOBAL_OFFSET_VOXELS;
    return true;
}

#endif
