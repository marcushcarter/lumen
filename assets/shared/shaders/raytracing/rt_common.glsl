#ifndef RT_COMMON_GLSL
#define RT_COMMON_GLSL

const uint RT_NONE = 0xFFFFFFFFu;
const uint RT_INSTANCE_SKINNED = 1u << 0u;
const uint RT_BACKEND_HARDWARE = 1u;
const uint RT_TLAS_STACK = 32u;
const uint RT_BLAS_STACK = 48u;

struct RtNode {
    vec3 lo[2];
    vec3 hi[2];
    uint child[2];
    uint count[2];
};

layout(buffer_reference, scalar) readonly buffer RtPositionBuffer { vec3 data[]; };
layout(buffer_reference, scalar) readonly buffer RtAttributeBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer RtIndexBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer RtSlotBuffer { uint data[]; };
layout(buffer_reference, scalar) readonly buffer RtNodeBuffer { RtNode data[]; };
layout(buffer_reference, scalar) readonly buffer RtSkinBuffer { uvec2 data[]; };
layout(buffer_reference, scalar) readonly buffer RtLevelBuffer { uint data[]; };

struct RtMesh {
    RtPositionBuffer positions;
    RtAttributeBuffer attributes;
    RtIndexBuffer indices;
    RtSlotBuffer slots;
    RtNodeBuffer nodes;
    RtSkinBuffer skin;
    RtLevelBuffer levels;
    uvec2 blas;
    uint vertex_count;
    uint tri_count;
    uint node_count;
    uint level_count;
    vec2 uv_min;
    vec2 uv_extent;
};

layout(buffer_reference, scalar) readonly buffer RtMeshBuffer { RtMesh data[]; };

struct RtInstance {
    vec4 world_to_object[3];
    vec4 object_to_world[3];
    RtPositionBuffer positions;
    RtNodeBuffer nodes;
    uint mesh;
    uint slot_base;
    uint flags;
    uint entity;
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
};

layout(buffer_reference, scalar) readonly buffer RtSkinJobBuffer { RtSkinJob data[]; };

struct RtHit {
    float t;
    uint instance;
    uint tri;
    vec2 bary;
};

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
    if (abs(det) < 1e-14) return false;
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
