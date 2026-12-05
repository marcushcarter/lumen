#ifndef SDF_SCENE_TRACE_GLSL
#define SDF_SCENE_TRACE_GLSL

#include "sdf/global_sdf.glsl"
#include "sdf/sdf_terrain.glsl"

const uint SCENE_ITEM_NONE = 0xFFFFFFFFu;
const uint NEAR_STEPS = 192u;
const uint SHADOW_STEPS = 96u;
const float NEAR_RANGE_FULL = 1e9;
const float NEAR_RANGE_GI = 6.0;
const float NEAR_HIT = 0.01;
const float NEAR_HIT_SLOPE = 0.0005;
const float SHADOW_HIT_SCALE = 3.0;
const float NEAR_MIN_STEP = 0.005;
const float NEAR_OFFSET_MIN = 0.03;
const float NEAR_THICKEN_VOXELS = 0.5;
const float NEAR_THICKEN_MAX = 0.1;
const float TERRAIN_OFFSET = 0.05;
const float GLOBAL_OFFSET_VOXELS = 1.5;
const float GLOBAL_SKIP_VOXELS = 0.5;
const float CELL_EXIT_EPSILON = 0.001;
const float ITEM_BOX_ROUNDING = 0.5;
const float ITEM_STEPS_PER_VOXEL = 8.0;

uint g_scene_skip_owner = SCENE_ITEM_NONE;
const int NEAR_EXIT = 0;
const int NEAR_HIT_RESULT = 1;
const int NEAR_BEYOND = 2;

struct SceneHit {
    vec3 position;
    vec3 normal;
    uint item;
    float offset;
};

vec3 item_local(uint p_index, vec3 p_world) {
    const vec4 w = vec4(p_world, 1.0);
    return vec3(dot(pc.info.items.data[p_index].world_to_local[0], w), dot(pc.info.items.data[p_index].world_to_local[1], w), dot(pc.info.items.data[p_index].world_to_local[2], w));
}

float mesh_voxel_distance(MeshSdfBuffer p_data, uvec3 p_dims, uvec3 p_v) {
    return float(bitfieldExtract(int(mesh_sdf_voxel(p_data, p_dims, p_v)), 0, 8)) * (1.0 / ITEM_STEPS_PER_VOXEL);
}

float mesh_distance(MeshSdfBuffer p_data, uvec3 p_dims, float p_voxel, vec3 p_origin, vec3 p_local) {
    const vec3 last = vec3(p_dims) - 1.0;
    const vec3 g = (p_local - p_origin) / p_voxel;
    const vec3 c = clamp(g, vec3(0.0), last);
    const float outside = length(g - c) * p_voxel;
    const uvec3 b = uvec3(min(floor(c), last - 1.0));
    const vec3 f = c - vec3(b);
    const float d000 = mesh_voxel_distance(p_data, p_dims, b);
    const float d100 = mesh_voxel_distance(p_data, p_dims, b + uvec3(1, 0, 0));
    const float d010 = mesh_voxel_distance(p_data, p_dims, b + uvec3(0, 1, 0));
    const float d110 = mesh_voxel_distance(p_data, p_dims, b + uvec3(1, 1, 0));
    const float d001 = mesh_voxel_distance(p_data, p_dims, b + uvec3(0, 0, 1));
    const float d101 = mesh_voxel_distance(p_data, p_dims, b + uvec3(1, 0, 1));
    const float d011 = mesh_voxel_distance(p_data, p_dims, b + uvec3(0, 1, 1));
    const float d111 = mesh_voxel_distance(p_data, p_dims, b + uvec3(1, 1, 1));
    const float d = mix(mix(mix(d000, d100, f.x), mix(d010, d110, f.x), f.y), mix(mix(d001, d101, f.x), mix(d011, d111, f.x), f.y), f.z);
    return d * p_voxel + outside;
}

float box_distance(vec3 p_local, vec3 p_half) {
    const float r = min(p_half.x, min(p_half.y, p_half.z)) * ITEM_BOX_ROUNDING;
    const vec3 q = abs(p_local) - (p_half - r);
    return length(max(q, vec3(0.0))) + min(max(q.x, max(q.y, q.z)), 0.0) - r;
}

float item_distance(uint p_index, vec3 p_world) {
    const vec3 local = item_local(p_index, p_world);
    const float scale = pc.info.items.data[p_index].scale;
    if (pc.info.items.data[p_index].kind == GSDF_ITEM_MESH) {
        MeshSdfBuffer data = pc.info.items.data[p_index].data;
        return mesh_distance(data, pc.info.items.data[p_index].dims, pc.info.items.data[p_index].voxel, pc.info.items.data[p_index].origin, local) * scale - pc.info.items.data[p_index].expand;
    }
    return box_distance(local, pc.info.items.data[p_index].box_half) * scale;
}

float aabb_distance(vec3 p_world, vec3 p_min, vec3 p_max) {
    return length(max(max(p_min - p_world, p_world - p_max), vec3(0.0)));
}

bool near_cell(vec3 p_world, out uvec3 r_cell) {
    r_cell = uvec3(0u);
    const vec3 g = floor((p_world - pc.info.near_origin.xyz) / pc.info.near_origin.w);
    if (any(lessThan(g, vec3(0.0))) || any(greaterThanEqual(g, vec3(float(pc.info.near_res))))) return false;
    r_cell = uvec3(g);
    return true;
}

uint near_cell_index(uvec3 p_cell) {
    return (p_cell.z * pc.info.near_res + p_cell.y) * pc.info.near_res + p_cell.x;
}

float near_cell_exit(vec3 p_origin, vec3 p_dir, uvec3 p_cell) {
    const vec3 lo = pc.info.near_origin.xyz + vec3(p_cell) * pc.info.near_origin.w;
    const vec3 hi = lo + pc.info.near_origin.w;
    const vec3 inv = 1.0 / mix(p_dir, vec3(1e-8), equal(p_dir, vec3(0.0)));
    const vec3 t = mix((lo - p_origin) * inv, (hi - p_origin) * inv, greaterThan(p_dir, vec3(0.0)));
    return min(t.x, min(t.y, t.z));
}

float near_distance(vec3 p_world, uint p_begin, uint p_end, out uint r_item) {
    float best = pc.info.near_margin;
    r_item = SCENE_ITEM_NONE;
    for (uint i = p_begin; i < p_end; i++) {
        const uint index = pc.info.near_items.data[i];
        const vec4 lo = pc.info.item_bounds.data[index].min_expand;
        const vec4 hi = pc.info.item_bounds.data[index].max;
        if (aabb_distance(p_world, lo.xyz, hi.xyz) - lo.w >= best) continue;
        if (g_scene_skip_owner != SCENE_ITEM_NONE && floatBitsToUint(hi.w) == g_scene_skip_owner) continue;
        const float d = item_distance(index, p_world);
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

int near_trace(vec3 p_origin, vec3 p_dir, float p_tmax, float p_near_max, uint p_steps, float p_hit_scale, float p_cone, out float r_t, out uint r_item) {
    r_item = SCENE_ITEM_NONE;
    const float global_voxel = pc.info.level_count > 0u ? pc.info.level[0].w : 0.0;
    float t = 0.0;
    for (uint i = 0u; i < p_steps; i++) {
        const vec3 p = p_origin + p_dir * t;
        uvec3 cell;
        if (t > p_near_max || !near_cell(p, cell)) {
            r_t = t;
            return NEAR_EXIT;
        }
        if (global_voxel > 0.0 && gsdf_inside(pc.info, 0u, p)) {
            const float dg = gsdf_sample_safe(pc.sdf, pc.info, 0u, p);
            if (dg > global_voxel * GLOBAL_SKIP_VOXELS) {
                t += dg;
                if (t > p_tmax) {
                    r_t = t;
                    return NEAR_BEYOND;
                }
                continue;
            }
        }
        const uint index = near_cell_index(cell);
        const uint begin = pc.info.near_offsets.data[index];
        const uint end = pc.info.near_offsets.data[index + 1u];
        if (begin == end && sdf_terrain_distance(pc.terrain, p) > pc.info.near_margin) {
            t = max(t + NEAR_MIN_STEP, near_cell_exit(p_origin, p_dir, cell) + CELL_EXIT_EPSILON);
            if (t > p_tmax) {
                r_t = t;
                return NEAR_BEYOND;
            }
            continue;
        }
        uint item;
        const float d = near_distance(p, begin, end, item);
        float eps = (NEAR_HIT + t * NEAR_HIT_SLOPE) * p_hit_scale + t * p_cone;
        if (d < NEAR_THICKEN_MAX && d >= eps && item < pc.info.item_count && pc.info.items.data[item].kind == GSDF_ITEM_MESH) eps = max(eps, pc.info.items.data[item].voxel * pc.info.items.data[item].scale * NEAR_THICKEN_VOXELS);
        if (d < eps && item != SCENE_ITEM_NONE) {
            r_t = t;
            r_item = item;
            return NEAR_HIT_RESULT;
        }
        t += max(d, max(NEAR_MIN_STEP, t * p_cone));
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
    const float h = pc.info.items.data[p_item].kind == GSDF_ITEM_MESH ? max(pc.info.items.data[p_item].voxel * pc.info.items.data[p_item].scale * 0.5, 0.005) : 0.005;
    const vec3 n = vec3(
        item_distance(p_item, p_world + vec3(h, 0.0, 0.0)) - item_distance(p_item, p_world - vec3(h, 0.0, 0.0)),
        item_distance(p_item, p_world + vec3(0.0, h, 0.0)) - item_distance(p_item, p_world - vec3(0.0, h, 0.0)),
        item_distance(p_item, p_world + vec3(0.0, 0.0, h)) - item_distance(p_item, p_world - vec3(0.0, 0.0, h)));
    const float len = length(n);
    return len > 1e-6 ? n / len : vec3(0.0, 1.0, 0.0);
}

float near_offset(uint p_item) {
    if (p_item == GSDF_TERRAIN) return TERRAIN_OFFSET;
    if (pc.info.items.data[p_item].kind != GSDF_ITEM_MESH) return NEAR_OFFSET_MIN;
    return max(pc.info.items.data[p_item].voxel * pc.info.items.data[p_item].scale, NEAR_OFFSET_MIN);
}

bool scene_trace_ex(vec3 p_origin, vec3 p_dir, float p_tmax, float p_near_max, uint p_near_steps, uint p_global_steps, float p_cone, out SceneHit r_hit) {
    r_hit.position = vec3(0.0);
    r_hit.normal = vec3(0.0, 1.0, 0.0);
    r_hit.item = SCENE_ITEM_NONE;
    r_hit.offset = 0.0;
    float near_t;
    uint item;
    const int near = near_trace(p_origin, p_dir, p_tmax, p_near_max, p_near_steps, 1.0, p_cone, near_t, item);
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
    const bool global_hit = p_cone > 0.0 ? gsdf_trace_cone(pc.sdf, pc.info, start, p_dir, p_tmax - near_t, p_global_steps, p_cone, t, level) : gsdf_trace(pc.sdf, pc.info, start, p_dir, p_tmax - near_t, t, level);
    if (!global_hit) return false;
    r_hit.position = start + p_dir * t;
    r_hit.normal = gsdf_normal(pc.sdf, pc.info, level, r_hit.position);
    r_hit.item = gsdf_item_at(pc.sdf, pc.info, level, r_hit.position);
    r_hit.offset = pc.info.level[level].w * GLOBAL_OFFSET_VOXELS;
    return true;
}

bool scene_trace(vec3 p_origin, vec3 p_dir, float p_tmax, float p_near_max, out SceneHit r_hit) {
    return scene_trace_ex(p_origin, p_dir, p_tmax, p_near_max, NEAR_STEPS, GSDF_TRACE_STEPS, 0.0, r_hit);
}

bool scene_occluded(vec3 p_origin, vec3 p_dir, float p_tmax) {
    float near_t;
    uint item;
    const int near = near_trace(p_origin, p_dir, p_tmax, NEAR_RANGE_FULL, SHADOW_STEPS, SHADOW_HIT_SCALE, 0.0, near_t, item);
    if (near == NEAR_HIT_RESULT) return true;
    if (near == NEAR_BEYOND || near_t >= p_tmax) return false;
    float t;
    uint level;
    return gsdf_trace(pc.sdf, pc.info, p_origin + p_dir * near_t, p_dir, p_tmax - near_t, t, level);
}

#endif
