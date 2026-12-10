#ifndef TLAS_GLSL
#define TLAS_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint TLAS_LEAF_BIT = 0x80000000u;
const uint TLAS_GROUP_SIZE = 256u;
const uint TLAS_RADIX_BITS = 4u;
const uint TLAS_RADIX_BINS = 16u;
const uint TLAS_HEADER_WORDS = 16u;
const uint TLAS_BOX_WORDS = 8u;

struct TlasNode {
    vec3 lo0;
    uint child0;
    vec3 hi0;
    uint child1;
    vec3 lo1;
    uint _pad0;
    vec3 hi1;
    uint _pad1;
};

struct TraceInstance {
    vec4 rows[3];
    uint mesh_id;
    uint slot_base;
    uint tint;
    uint skinned;
    uint proxy;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

const uint TRACE_SKINNED_NONE = 0xFFFFFFFFu;

layout(buffer_reference, scalar) readonly buffer TlasNodeBuffer { TlasNode data[]; };
layout(buffer_reference, scalar) readonly buffer TraceInstanceBuffer { TraceInstance data[]; };

uint tlas_groups(uint p_count) { return (p_count + TLAS_GROUP_SIZE - 1u) / TLAS_GROUP_SIZE; }
uint tlas_boxes(uint p_count) { return TLAS_HEADER_WORDS; }
uint tlas_keys_a(uint p_count) { return TLAS_HEADER_WORDS + p_count * TLAS_BOX_WORDS; }
uint tlas_vals_a(uint p_count) { return tlas_keys_a(p_count) + p_count; }
uint tlas_keys_b(uint p_count) { return tlas_vals_a(p_count) + p_count; }
uint tlas_vals_b(uint p_count) { return tlas_keys_b(p_count) + p_count; }
uint tlas_hist(uint p_count) { return tlas_vals_b(p_count) + p_count; }
uint tlas_parents(uint p_count) { return tlas_hist(p_count) + TLAS_RADIX_BINS * tlas_groups(p_count); }
uint tlas_flags(uint p_count) { return tlas_parents(p_count) + p_count * 2u; }

#endif
