#ifndef RT_COMMON_GLSL
#define RT_COMMON_GLSL

const uint RT_NONE = 0xFFFFFFFFu;
const uint RT_INSTANCE_SKINNED = 1u << 0u;
const uint RT_INSTANCE_INDEX16 = 1u << 1u;
const uint RT_BACKEND_HARDWARE = 1u;
const uint RT_WIDTH = 4u;
const uint RT_TLAS_STACK = 32u;
const uint RT_BLAS_STACK = 64u;
const int RT_EXPONENT_MIN = -126;
const int RT_EXPONENT_MAX = 127;

struct RtNode {
    vec3 origin;
    uint exponents;
    uint lo[3];
    uint hi[3];
    uint child[4];
    uint counts;
    uint _pad;
};

struct RtLod {
    uint vertex_count;
    uint tri_first;
    uint tri_count;
    uint index_offset;
    uint index16;
    uint node_first;
    uint node_count;
    uint level_first;
    uint level_count;
    float error;
};

layout(buffer_reference, scalar) readonly buffer RtPositionBuffer { vec3 data[]; };
layout(buffer_reference, scalar) readonly buffer RtQuantBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer RtAttributeBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer RtIndexBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer RtSlotBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer RtNodeBuffer { RtNode data[]; };
layout(buffer_reference, scalar) readonly buffer RtSkinBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer RtLevelBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer RtLodBuffer { RtLod data[]; };

struct RtMesh {
    RtQuantBuffer positions;
    RtAttributeBuffer attributes;
    RtIndexBuffer indices;
    RtSlotBuffer slots;
    RtNodeBuffer nodes;
    RtSkinBuffer skin;
    RtLevelBuffer levels;
    RtLodBuffer lods;
    uint vertex_count;
    uint tri_count;
    uint node_count;
    uint lod_count;
    vec2 uv_min;
    vec2 uv_extent;
    vec3 center;
    uint slot_width;
    vec3 half_extent;
    uint _pad;
};

layout(buffer_reference, scalar) readonly buffer RtMeshBuffer { RtMesh data[]; };

struct RtInstance {
    vec4 world_to_object[3];
    vec4 object_to_world[3];
    uvec2 positions;
    RtNodeBuffer nodes;
    RtIndexBuffer indices;
    uint tri_first;
    uint lod;
    uint mesh;
    uint slot_base;
    uint flags;
    uint entity;
    uint tint;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

layout(buffer_reference, scalar) readonly buffer RtInstanceBuffer { RtInstance data[]; };
layout(buffer_reference, scalar) readonly buffer RtOrderBuffer { uint data[]; };

layout(buffer_reference, scalar) readonly buffer RtSceneBuffer {
    RtInstanceBuffer instances;
    RtNodeBuffer nodes;
    RtOrderBuffer order;
    RtMeshBuffer meshes;
    uvec2 tlas;
    uint static_root;
    uint dynamic_root;
    uint instance_count;
    uint backend;
    uint _pad0;
    uint _pad1;
};

struct RtSkinJob {
    uint mesh;
    uint joint_base;
    uint vertex_offset;
    uint node_offset;
    uint lod;
    uint vertex_count;
    uint _pad0;
    uint _pad1;
};

layout(buffer_reference, scalar) readonly buffer RtSkinJobBuffer { RtSkinJob data[]; };

struct RtHit {
    float t;
    uint instance;
    uint tri;
    vec2 bary;
};

vec3 rt_quant(uvec2 p_w) {
    const vec3 q = vec3(float(int(p_w.x << 16u) >> 16), float(int(p_w.x) >> 16), float(int(p_w.y << 16u) >> 16));
    return max(q * (1.0 / 32767.0), vec3(-1.0));
}

uint rt_index_at(RtIndexBuffer p_indices, uint p_byte_offset, uint p_i, bool p_16) {
    if (p_16) {
        const uint e = (p_byte_offset >> 1u) + p_i;
        const uint w = p_indices.data[e >> 1u];
        return (e & 1u) != 0u ? (w >> 16u) : (w & 0xFFFFu);
    }
    return p_indices.data[(p_byte_offset >> 2u) + p_i];
}

uint rt_index(RtInstance p_instance, uint p_i) {
    return rt_index_at(p_instance.indices, 0u, p_i, (p_instance.flags & RT_INSTANCE_INDEX16) != 0u);
}

vec3 rt_vertex(RtInstance p_instance, uint p_v) {
    if ((p_instance.flags & RT_INSTANCE_SKINNED) != 0u) return RtPositionBuffer(p_instance.positions).data[p_v];
    return rt_quant(RtQuantBuffer(p_instance.positions).data[p_v]);
}

uint rt_slot(RtMesh p_mesh, uint p_tri) {
    if (p_mesh.slot_width == 0u) return 0u;
    const uint byte_index = p_tri * p_mesh.slot_width;
    const uint w = p_mesh.slots.data[byte_index >> 2u];
    if (p_mesh.slot_width == 4u) return w;
    const uint shift = (byte_index & 3u) * 8u;
    return (w >> shift) & (p_mesh.slot_width == 1u ? 0xFFu : 0xFFFFu);
}

uint rt_count(RtNode p_node, uint p_slot) {
    return bitfieldExtract(p_node.counts, int(8u * p_slot), 8);
}

vec3 rt_scale(RtNode p_node) {
    const int e = int(p_node.exponents);
    return vec3(exp2(float(bitfieldExtract(e, 0, 8))), exp2(float(bitfieldExtract(e, 8, 8))), exp2(float(bitfieldExtract(e, 16, 8))));
}

void rt_child_box(RtNode p_node, vec3 p_scale, uint p_slot, out vec3 r_lo, out vec3 r_hi) {
    const int bit = int(8u * p_slot);
    const uvec3 ql = uvec3(bitfieldExtract(p_node.lo[0], bit, 8), bitfieldExtract(p_node.lo[1], bit, 8), bitfieldExtract(p_node.lo[2], bit, 8));
    const uvec3 qh = uvec3(bitfieldExtract(p_node.hi[0], bit, 8), bitfieldExtract(p_node.hi[1], bit, 8), bitfieldExtract(p_node.hi[2], bit, 8));
    r_lo = p_node.origin + vec3(ql) * p_scale;
    r_hi = p_node.origin + vec3(qh) * p_scale;
}

void rt_node_box(RtNode p_node, out vec3 r_lo, out vec3 r_hi) {
    const vec3 scale = rt_scale(p_node);
    r_lo = vec3(3.4e38);
    r_hi = vec3(-3.4e38);
    for (uint s = 0u; s < RT_WIDTH; s++) {
        if (p_node.child[s] == RT_NONE) continue;
        vec3 l, h;
        rt_child_box(p_node, scale, s, l, h);
        r_lo = min(r_lo, l);
        r_hi = max(r_hi, h);
    }
}

void rt_pack(inout RtNode r_node, vec3 p_lo[4], vec3 p_hi[4]) {
    vec3 lo = vec3(3.4e38);
    vec3 hi = vec3(-3.4e38);
    for (uint s = 0u; s < RT_WIDTH; s++) {
        if (r_node.child[s] == RT_NONE) continue;
        lo = min(lo, p_lo[s]);
        hi = max(hi, p_hi[s]);
    }
    r_node.origin = lo;
    vec3 scale;
    uint exponents = 0u;
    for (int a = 0; a < 3; a++) {
        const float extent = hi[a] - lo[a];
        int e = extent > 0.0 ? int(ceil(log2(extent / 255.0))) : RT_EXPONENT_MIN;
        e = clamp(e, RT_EXPONENT_MIN, RT_EXPONENT_MAX);
        if (e < RT_EXPONENT_MAX && exp2(float(e)) * 255.0 < extent) e++;
        scale[a] = exp2(float(e));
        exponents |= (uint(e) & 0xFFu) << uint(8 * a);
    }
    r_node.exponents = exponents;
    for (int a = 0; a < 3; a++) {
        r_node.lo[a] = 0u;
        r_node.hi[a] = 0u;
    }
    for (uint s = 0u; s < RT_WIDTH; s++) {
        if (r_node.child[s] == RT_NONE) continue;
        for (int a = 0; a < 3; a++) {
            float ql = clamp(floor((p_lo[s][a] - lo[a]) / scale[a]), 0.0, 255.0);
            float qh = clamp(ceil((p_hi[s][a] - lo[a]) / scale[a]), 0.0, 255.0);
            if (ql > 0.0 && lo[a] + ql * scale[a] > p_lo[s][a]) ql -= 1.0;
            if (qh < 255.0 && lo[a] + qh * scale[a] < p_hi[s][a]) qh += 1.0;
            r_node.lo[a] |= uint(ql) << (8u * s);
            r_node.hi[a] |= uint(qh) << (8u * s);
        }
    }
}

vec3 rt_point(vec4 p_rows[3], vec3 p_p) {
    const vec4 h = vec4(p_p, 1.0);
    return vec3(dot(p_rows[0], h), dot(p_rows[1], h), dot(p_rows[2], h));
}

vec3 rt_vector(vec4 p_rows[3], vec3 p_v) {
    return vec3(dot(p_rows[0].xyz, p_v), dot(p_rows[1].xyz, p_v), dot(p_rows[2].xyz, p_v));
}

vec3 rt_normal_to_world(vec4 p_world_to_object[3], vec3 p_n) {
    return p_world_to_object[0].xyz * p_n.x + p_world_to_object[1].xyz * p_n.y + p_world_to_object[2].xyz * p_n.z;
}

vec3 rt_inverse_dir(vec3 p_d) {
    const vec3 safe = vec3(abs(p_d.x) > 1e-20 ? p_d.x : 1e-20, abs(p_d.y) > 1e-20 ? p_d.y : 1e-20, abs(p_d.z) > 1e-20 ? p_d.z : 1e-20);
    return 1.0 / safe;
}

bool rt_box(vec3 p_o, vec3 p_inv_d, vec3 p_lo, vec3 p_hi, float p_tmax, out float r_tnear) {
    const vec3 t0 = (p_lo - p_o) * p_inv_d;
    const vec3 t1 = (p_hi - p_o) * p_inv_d;
    const vec3 tn = min(t0, t1);
    const vec3 tf = max(t0, t1);
    r_tnear = max(max(tn.x, tn.y), max(tn.z, 0.0));
    const float tfar = min(min(tf.x, tf.y), min(tf.z, p_tmax));
    return r_tnear <= tfar;
}

bool rt_triangle(vec3 p_o, vec3 p_d, vec3 p_0, vec3 p_1, vec3 p_2, float p_tmax, out float r_t, out vec2 r_bary) {
    const vec3 e1 = p_1 - p_0;
    const vec3 e2 = p_2 - p_0;
    const vec3 pv = cross(p_d, e2);
    const float det = dot(e1, pv);
    r_t = 0.0;
    r_bary = vec2(0.0);
    if (abs(det) < 1e-20) return false;
    const float inv = 1.0 / det;
    const vec3 tv = p_o - p_0;
    const float u = dot(tv, pv) * inv;
    if (u < 0.0 || u > 1.0) return false;
    const vec3 qv = cross(tv, e1);
    const float v = dot(p_d, qv) * inv;
    if (v < 0.0 || u + v > 1.0) return false;
    r_t = dot(e2, qv) * inv;
    r_bary = vec2(u, v);
    return r_t > 0.0 && r_t < p_tmax;
}

#endif
