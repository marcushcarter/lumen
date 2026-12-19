#ifndef GEOMETRY_GLSL
#define GEOMETRY_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require

#include "common/material.glsl"

struct Meshlet {
    uint index_base;
    uint index_count;
    vec4 cull_sphere;
    uint lod;
    uint vertex_offset;
};

struct MeshLod {
    uint meshlet_first;
    uint meshlet_count;
    uint page_first;
    uint page_count;
    float error;
    uint tri_count;
    uint flags;
    uint vertex_count;
};

const uint LOD_FLAG_PROXY = 1u;

struct Mesh {
    uint meshlet_base;
    uint meshlet_count;
    uint slot_count;
    uint lod_base;
    uint lod_count;
    uint page_base;
    uint page_count;
    uint flags;
    vec3 pos_min, pos_extent;
    vec2 uv_min, uv_extent;
    vec4 bounds_sphere;
    uint sdf;
};

const uint SDF_NONE = 0xFFFFFFFFu;

layout(buffer_reference, scalar) readonly buffer MeshLodBuffer { MeshLod data[]; };
layout(buffer_reference, scalar) readonly buffer PageMeshletsBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer PageResidentBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer PageStampBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer StreamRequestBuffer { uint count; uint _pad; uvec2 data[]; };

const uint MESH_FLAG_STREAMED = 1u;

const uint PAGE_ABSENT = 0u;
const uint PAGE_STREAMED = 1u;
const uint PAGE_PERMANENT = 2u;
const uint STREAM_REQUEST_RESIDENT_BIT = 0x80000000u;
layout(buffer_reference, scalar) readonly buffer TriSlotBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer SlotTableBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer MeshletBuffer { Meshlet data[]; };
struct MeshletStreams {
    uint position;
    uint attrib;
    uint skin;
    uint pos_lo_xy;
    uint pos_lo_z_count;
    uint uv_lo;
    uint bits;
    uint skin_format;
};

layout(buffer_reference, scalar) readonly buffer MeshBuffer { Mesh data[]; };
layout(buffer_reference, scalar) readonly buffer UintBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer StreamBuffer { uint data[]; };
layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer MeshletStreamsBuffer { MeshletStreams data[]; };
layout(buffer_reference, scalar) readonly buffer MeshletBoundsBuffer { uvec4 data[]; };

const uint LOCAL_TRI_SLOT_OVERFLOW = 255u;
const uint MESHLET_SLOT_MIXED = 0xFFFFFFFFu;

const uint SLOT_BIN_SHIFT = 29u;
const uint SLOT_MATERIAL_MASK = (1u << SLOT_BIN_SHIFT) - 1u;

layout(buffer_reference, scalar) readonly buffer GeometryBuffer {
    TriSlotBuffer tri_slots;
    SlotTableBuffer slot_table;
    MeshletBuffer meshlets;
    MeshLodBuffer lods;
    StreamBuffer skin;
    MeshBuffer meshes;
    MeshletStreamsBuffer meshlet_streams;
    UintBuffer local_triangles;
    StreamBuffer positions;
    StreamBuffer attributes;
    MaterialBuffer materials;
    UintBuffer meshlet_slots;
    MeshletBoundsBuffer meshlet_bounds;
    UintBuffer meshlet_cones;
    PageMeshletsBuffer page_meshlets;
    PageResidentBuffer page_resident;
    PageStampBuffer page_stamp;
    StreamRequestBuffer stream_requests;
    uint stream_frame;
    uint stream_request_capacity;
    UintBuffer sdfs;
};

mat3 obb_quat_axes(vec4 p_q) {
    const vec4 q = normalize(p_q);
    const float x = q.x, y = q.y, z = q.z, w = q.w;
    return mat3(
        vec3(1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y + w * z), 2.0 * (x * z - w * y)),
        vec3(2.0 * (x * y - w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z + w * x)),
        vec3(2.0 * (x * z + w * y), 2.0 * (y * z - w * x), 1.0 - 2.0 * (x * x + y * y)));
}

void meshlet_obb(GeometryBuffer p_geometry, Mesh p_mesh, uint p_meshlet, out vec3 r_center, out mat3 r_half_axes) {
    const uvec4 q = p_geometry.meshlet_bounds.data[p_meshlet];
    const vec3 c = vec3(q.x & 0xFFFFu, q.x >> 16u, q.y & 0xFFFFu) / 65535.0;
    const vec3 h = vec3(q.y >> 16u, q.z & 0xFFFFu, q.z >> 16u) / 65535.0 * length(p_mesh.pos_extent);
    const vec4 rot = vec4(float(int(q.w << 24u) >> 24), float(int(q.w << 16u) >> 24), float(int(q.w << 8u) >> 24), float(int(q.w) >> 24));
    const mat3 axes = obb_quat_axes(rot);
    r_center = p_mesh.pos_min + c * p_mesh.pos_extent;
    r_half_axes = mat3(axes[0] * h.x, axes[1] * h.y, axes[2] * h.z);
}

uint slot_material(uint p_entry) { return p_entry & SLOT_MATERIAL_MASK; }
uint slot_bin(uint p_entry) { return p_entry >> SLOT_BIN_SHIFT; }

uint geometry_tri_slot(GeometryBuffer p_geometry, uint p_tri_index, uint p_lt) {
    const uint slot = p_lt >> 24u;
    return slot == LOCAL_TRI_SLOT_OVERFLOW ? p_geometry.tri_slots.data[p_tri_index] : slot;
}

uint geometry_slot_entry(GeometryBuffer p_geometry, uint p_slot_base, uint p_slot) {
    return p_slot_base == 0u ? 0u : p_geometry.slot_table.data[p_slot_base + p_slot];
}

const uint STREAM_NORMAL_BITS = 12u;
const uint STREAM_WEIGHT_BITS = 8u;
const float STREAM_GRID_SCALE = 1.0 / 65535.0;
const float STREAM_NORMAL_SCALE = 2.0 / 4095.0;

uvec3 stream_window(StreamBuffer p_stream, uint p_word) {
    return uvec3(p_stream.data[p_word], p_stream.data[p_word + 1u], p_stream.data[p_word + 2u]);
}

uvec3 positions_window(GeometryBuffer p_geometry, uint p_word) {
    StreamBuffer b = p_geometry.positions;
    return stream_window(b, p_word);
}

uvec3 attributes_window(GeometryBuffer p_geometry, uint p_word) {
    StreamBuffer b = p_geometry.attributes;
    return stream_window(b, p_word);
}

uvec3 skin_window(GeometryBuffer p_geometry, uint p_word) {
    StreamBuffer b = p_geometry.skin;
    return stream_window(b, p_word);
}

uint window_bits(uvec3 p_window, uint p_offset, uint p_count) {
    if (p_count == 0u) return 0u;
    const uint i = p_offset >> 5u;
    const uint s = p_offset & 31u;
    const uint lo = i == 0u ? p_window.x : (i == 1u ? p_window.y : p_window.z);
    const uint hi = i == 0u ? p_window.y : p_window.z;
    uint v = lo >> s;
    if (s != 0u) v |= hi << (32u - s);
    return bitfieldExtract(v, 0, int(p_count));
}

MeshletStreams meshlet_streams(GeometryBuffer p_geometry, uint p_meshlet) {
    return p_geometry.meshlet_streams.data[p_meshlet];
}

uint meshlet_vertex_count(MeshletStreams p_streams) {
    return p_streams.pos_lo_z_count >> 16u;
}

vec3 stream_position_from(StreamBuffer p_positions, MeshletStreams p_streams, uint p_local, vec3 p_pos_min, vec3 p_pos_extent) {
    const uint bx = p_streams.bits & 31u;
    const uint by = (p_streams.bits >> 5u) & 31u;
    const uint bz = (p_streams.bits >> 10u) & 31u;
    const uint bit = p_local * (bx + by + bz);
    const uint o = bit & 31u;
    const uvec3 w = stream_window(p_positions, p_streams.position + (bit >> 5u));
    const uvec3 lo = uvec3(p_streams.pos_lo_xy & 0xFFFFu, p_streams.pos_lo_xy >> 16u, p_streams.pos_lo_z_count & 0xFFFFu);
    const uvec3 q = lo + uvec3(window_bits(w, o, bx), window_bits(w, o + bx, by), window_bits(w, o + bx + by, bz));
    return p_pos_min + vec3(q) * STREAM_GRID_SCALE * p_pos_extent;
}

vec3 stream_position(GeometryBuffer p_geometry, MeshletStreams p_streams, uint p_local, vec3 p_pos_min, vec3 p_pos_extent) {
    StreamBuffer b = p_geometry.positions;
    return stream_position_from(b, p_streams, p_local, p_pos_min, p_pos_extent);
}

uint stream_attribute_bit(MeshletStreams p_streams, uint p_local) {
    const uint bu = (p_streams.bits >> 15u) & 31u;
    const uint bv = (p_streams.bits >> 20u) & 31u;
    return p_local * (2u * STREAM_NORMAL_BITS + bu + bv);
}

vec2 stream_normal_oct_from(StreamBuffer p_attributes, MeshletStreams p_streams, uint p_local) {
    const uint bit = stream_attribute_bit(p_streams, p_local);
    const uint o = bit & 31u;
    const uint word = p_streams.attrib + (bit >> 5u);
    const uint x = p_attributes.data[word];
    const uint v = o == 0u ? x : (x >> o) | (p_attributes.data[word + 1u] << (32u - o));
    const uint nx = bitfieldExtract(v, 0, int(STREAM_NORMAL_BITS));
    const uint ny = bitfieldExtract(v, int(STREAM_NORMAL_BITS), int(STREAM_NORMAL_BITS));
    return vec2(nx, ny) * STREAM_NORMAL_SCALE - 1.0;
}

vec2 stream_normal_oct(GeometryBuffer p_geometry, MeshletStreams p_streams, uint p_local) {
    StreamBuffer b = p_geometry.attributes;
    return stream_normal_oct_from(b, p_streams, p_local);
}

vec2 stream_uv(GeometryBuffer p_geometry, MeshletStreams p_streams, uint p_local, vec2 p_uv_min, vec2 p_uv_extent) {
    const uint bu = (p_streams.bits >> 15u) & 31u;
    const uint bv = (p_streams.bits >> 20u) & 31u;
    const uint bit = stream_attribute_bit(p_streams, p_local) + 2u * STREAM_NORMAL_BITS;
    const uint o = bit & 31u;
    const uvec3 w = attributes_window(p_geometry, p_streams.attrib + (bit >> 5u));
    const uvec2 q = uvec2(p_streams.uv_lo & 0xFFFFu, p_streams.uv_lo >> 16u) + uvec2(window_bits(w, o, bu), window_bits(w, o + bu, bv));
    return p_uv_min + vec2(q) * STREAM_GRID_SCALE * p_uv_extent;
}

void stream_skin_from(StreamBuffer p_skin, MeshletStreams p_streams, uint p_local, out uvec4 r_joints, out vec4 r_weights) {
    const uint influences = p_streams.skin_format & 7u;
    const uint joint_bits = (p_streams.skin_format >> 3u) & 15u;
    const uint joint_lo = (p_streams.skin_format >> 8u) & 0xFFu;
    r_joints = uvec4(joint_lo);
    r_weights = vec4(0.0);
    if (influences == 0u) {
        r_weights.x = 1.0;
        return;
    }
    const uint bit = p_local * (influences * joint_bits + (influences - 1u) * STREAM_WEIGHT_BITS);
    const uint o = bit & 31u;
    const uvec3 w = stream_window(p_skin, p_streams.skin + (bit >> 5u));
    for (uint k = 0u; k < influences; k++) r_joints[k] = joint_lo + window_bits(w, o + k * joint_bits, joint_bits);
    const uint weight_bit = o + influences * joint_bits;
    uint rest = 255u;
    for (uint k = 0u; k + 1u < influences; k++) {
        const uint wk = window_bits(w, weight_bit + k * STREAM_WEIGHT_BITS, STREAM_WEIGHT_BITS);
        r_weights[k] = float(wk) / 255.0;
        rest -= wk;
    }
    r_weights[influences - 1u] = float(rest) / 255.0;
}

void stream_skin(GeometryBuffer p_geometry, MeshletStreams p_streams, uint p_local, out uvec4 r_joints, out vec4 r_weights) {
    StreamBuffer b = p_geometry.skin;
    stream_skin_from(b, p_streams, p_local, r_joints, r_weights);
}

bool ray_barycentrics(vec3 p_dir, vec3 p_0, vec3 p_1, vec3 p_2, out vec3 r_bary) {
    vec3 e1 = p_1 - p_0;
    vec3 e2 = p_2 - p_0;
    vec3 pv = cross(p_dir, e2);
    float det = dot(e1, pv);
    if (abs(det) < 1e-20) return false;
    float inv_det = 1.0 / det;
    vec3 tv = -p_0;
    float u = dot(tv, pv) * inv_det;
    vec3 qv = cross(tv, e1);
    float v = dot(p_dir, qv) * inv_det;
    r_bary = vec3(1.0 - u - v, u, v);
    return true;
}

vec3 oct_decode_unnormalized(vec2 p_f) {
    vec3 n = vec3(p_f, 1.0 - abs(p_f.x) - abs(p_f.y));
    float t = clamp(-n.z, 0.0, 1.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return n;
}

vec2 oct_encode(vec3 p_n) {
    vec2 p = p_n.xy * (1.0 / (abs(p_n.x) + abs(p_n.y) + abs(p_n.z)));
    if (p_n.z < 0.0) p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    return p;
}

vec3 oct_decode(vec2 p_f) {
    vec3 n = vec3(p_f, 1.0 - abs(p_f.x) - abs(p_f.y));
    float t = clamp(-n.z, 0.0, 1.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

#endif