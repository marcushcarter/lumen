#ifndef GLOBAL_SDF_GLSL
#define GLOBAL_SDF_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint GSDF_MAX_LEVELS = 8u;
const float GSDF_QUANT = 1024.0;
const float GSDF_ZERO = 32768.0;
const uint GSDF_TERRAIN = 0xFFFFu;
const uint GSDF_EMPTY = 0xFFFEu;
const uint GSDF_ITEM_MESH = 0u;
const uint GSDF_ITEM_BOX = 1u;
const vec3 GSDF_TERRAIN_ALBEDO = vec3(1.0);

layout(buffer_reference, scalar) buffer GlobalSdfBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer MeshSdfBuffer { uint data[]; };

struct SdfItem {
    vec4 world_to_local[3];
    MeshSdfBuffer data;
    uvec3 dims;
    float voxel;
    vec3 origin;
    uint slot_base;
    uint tint;
    uint kind;
    float scale;
    float expand;
    vec3 box_half;
    uint _pad0;
    vec3 bounds_min;
    uint _pad1;
    vec3 bounds_max;
    uint _pad2;
};

layout(buffer_reference, scalar) readonly buffer SdfItemBuffer { SdfItem data[]; };
layout(buffer_reference, scalar) readonly buffer SdfUintBuffer { uint data[]; };

struct SdfItemBounds {
    vec4 min_expand;
    vec4 max;
};

layout(buffer_reference, scalar) readonly buffer SdfItemBoundsBuffer { SdfItemBounds data[]; };

layout(buffer_reference, scalar) readonly buffer GlobalSdfInfo {
    vec4 level[GSDF_MAX_LEVELS];
    uvec4 wrap[GSDF_MAX_LEVELS];
    uint level_count;
    uint res;
    float band;
    uint item_count;
    SdfItemBuffer items;
    SdfUintBuffer near_offsets;
    SdfUintBuffer near_items;
    vec4 near_origin;
    uint near_res;
    float near_margin;
    SdfItemBoundsBuffer item_bounds;
};

uint mesh_sdf_voxel(MeshSdfBuffer p_data, uvec3 p_dims, uvec3 p_v) {
    const uint i = (p_v.z * p_dims.y + p_v.y) * p_dims.x + p_v.x;
    return (p_data.data[i >> 1u] >> ((i & 1u) * 16u)) & 0xFFFFu;
}

uint gsdf_encode(float p_voxels, uint p_material) {
    const uint q = uint(clamp(p_voxels * GSDF_QUANT + GSDF_ZERO, 0.0, 65535.0));
    return (q << 16u) | (p_material & 0xFFFFu);
}

float gsdf_decode(uint p_value) {
    return (float(p_value >> 16u) - GSDF_ZERO) * (1.0 / GSDF_QUANT);
}

uint gsdf_material(uint p_value) {
    return p_value & 0xFFFFu;
}

uint gsdf_index(GlobalSdfInfo p_info, uint p_level, uvec3 p_v) {
    const uint r = p_info.res;
    const uvec3 s = (p_v + p_info.wrap[p_level].xyz) % r;
    return p_level * r * r * r + (s.z * r + s.y) * r + s.x;
}

vec3 gsdf_voxel_position(GlobalSdfInfo p_info, uint p_level, uvec3 p_v) {
    return p_info.level[p_level].xyz + vec3(p_v) * p_info.level[p_level].w;
}

bool gsdf_inside(GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const vec3 g = (p_world - p_info.level[p_level].xyz) / p_info.level[p_level].w;
    return all(greaterThanEqual(g, vec3(1.0))) && all(lessThanEqual(g, vec3(float(p_info.res) - 2.0)));
}

float gsdf_sample_level(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const float voxel = p_info.level[p_level].w;
    const vec3 g = clamp((p_world - p_info.level[p_level].xyz) / voxel, vec3(0.0), vec3(float(p_info.res) - 1.001));
    const uvec3 b = uvec3(floor(g));
    const vec3 f = g - vec3(b);
    const float d000 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b)]);
    const float d100 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(1, 0, 0))]);
    const float d010 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(0, 1, 0))]);
    const float d110 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(1, 1, 0))]);
    const float d001 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(0, 0, 1))]);
    const float d101 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(1, 0, 1))]);
    const float d011 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(0, 1, 1))]);
    const float d111 = gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(1, 1, 1))]);
    const float dx00 = mix(d000, d100, f.x);
    const float dx10 = mix(d010, d110, f.x);
    const float dx01 = mix(d001, d101, f.x);
    const float dx11 = mix(d011, d111, f.x);
    return mix(mix(dx00, dx10, f.y), mix(dx01, dx11, f.y), f.z) * voxel;
}

const float GSDF_NEAREST_SLACK = 0.87;
const float GSDF_COARSE_VOXELS = 1.5;

float gsdf_sample_safe(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const float voxel = p_info.level[p_level].w;
    const uvec3 v = uvec3(clamp(round((p_world - p_info.level[p_level].xyz) / voxel), vec3(0.0), vec3(float(p_info.res) - 1.0)));
    return (gsdf_decode(p_sdf.data[gsdf_index(p_info, p_level, v)]) - GSDF_NEAREST_SLACK) * voxel;
}

float gsdf_distance(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const float coarse = gsdf_sample_safe(p_sdf, p_info, p_level, p_world);
    return coarse > p_info.level[p_level].w * GSDF_COARSE_VOXELS ? coarse : gsdf_sample_level(p_sdf, p_info, p_level, p_world);
}

int gsdf_level_at(GlobalSdfInfo p_info, vec3 p_world) {
    for (uint l = 0u; l < p_info.level_count; l++) {
        if (gsdf_inside(p_info, l, p_world)) return int(l);
    }
    return -1;
}

uint gsdf_item_at(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const vec3 g = clamp((p_world - p_info.level[p_level].xyz) / p_info.level[p_level].w, vec3(0.0), vec3(float(p_info.res) - 1.001));
    const uvec3 b = uvec3(floor(g));
    uint best = GSDF_EMPTY;
    float best_d = 3.4e38;
    for (uint c = 0u; c < 8u; c++) {
        const uint v = p_sdf.data[gsdf_index(p_info, p_level, b + uvec3(c & 1u, (c >> 1u) & 1u, c >> 2u))];
        const float d = gsdf_decode(v);
        if (d < best_d && gsdf_material(v) != GSDF_EMPTY) {
            best_d = d;
            best = gsdf_material(v);
        }
    }
    return best;
}

vec3 gsdf_normal(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, uint p_level, vec3 p_world) {
    const float h = p_info.level[p_level].w * 0.5;
    const vec3 n = vec3(
        gsdf_sample_level(p_sdf, p_info, p_level, p_world + vec3(h, 0.0, 0.0)) - gsdf_sample_level(p_sdf, p_info, p_level, p_world - vec3(h, 0.0, 0.0)),
        gsdf_sample_level(p_sdf, p_info, p_level, p_world + vec3(0.0, h, 0.0)) - gsdf_sample_level(p_sdf, p_info, p_level, p_world - vec3(0.0, h, 0.0)),
        gsdf_sample_level(p_sdf, p_info, p_level, p_world + vec3(0.0, 0.0, h)) - gsdf_sample_level(p_sdf, p_info, p_level, p_world - vec3(0.0, 0.0, h)));
    const float len = length(n);
    return len > 1e-6 ? n / len : vec3(0.0, 1.0, 0.0);
}

const uint GSDF_TRACE_STEPS = 384u;
const float GSDF_HIT_VOXELS = 0.15;
const float GSDF_MIN_STEP_VOXELS = 0.15;

bool gsdf_trace(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, vec3 p_origin, vec3 p_dir, float p_tmax, out float r_t, out uint r_level) {
    r_t = 0.0;
    r_level = 0u;
    float t = 0.0;
    for (uint i = 0u; i < GSDF_TRACE_STEPS; i++) {
        const vec3 p = p_origin + p_dir * t;
        const int level = gsdf_level_at(p_info, p);
        if (level < 0) return false;
        const float voxel = p_info.level[level].w;
        const float d = gsdf_distance(p_sdf, p_info, uint(level), p);
        if (d < voxel * GSDF_HIT_VOXELS) {
            r_t = t;
            r_level = uint(level);
            return true;
        }
        t += max(d, voxel * GSDF_MIN_STEP_VOXELS);
        if (t > p_tmax) return false;
    }
    return false;
}

bool g_trace_exhausted = false;

bool gsdf_trace_cone(GlobalSdfBuffer p_sdf, GlobalSdfInfo p_info, vec3 p_origin, vec3 p_dir, float p_tmax, uint p_steps, float p_cone, out float r_t, out uint r_level) {
    r_t = 0.0;
    r_level = 0u;
    int level = gsdf_level_at(p_info, p_origin);
    if (level < 0) return false;
    float t = 0.0;
    for (uint i = 0u; i < p_steps; i++) {
        const vec3 p = p_origin + p_dir * t;
        while (uint(level) < p_info.level_count && !gsdf_inside(p_info, uint(level), p)) level++;
        if (uint(level) >= p_info.level_count) return false;
        const float voxel = p_info.level[level].w;
        const float d = gsdf_distance(p_sdf, p_info, uint(level), p);
        const float eps = max(voxel * GSDF_HIT_VOXELS, t * p_cone);
        if (d < eps) {
            r_t = t;
            r_level = uint(level);
            return true;
        }
        t += max(d, max(voxel * GSDF_MIN_STEP_VOXELS, eps));
        if (t > p_tmax) return false;
    }
    r_t = t;
    r_level = uint(level);
    g_trace_exhausted = true;
    return true;
}

#endif
