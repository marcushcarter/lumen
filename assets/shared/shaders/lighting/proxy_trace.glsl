#ifndef PROXY_TRACE_GLSL
#define PROXY_TRACE_GLSL

#include "common/geometry.glsl"
#include "common/color.glsl"
#include "common/tlas.glsl"

struct ProxyTlas {
    TlasNodeBuffer nodes;
    TraceInstanceBuffer instances;
    uint count;
};

struct ProxyScene {
    GeometryBuffer geometry;
    UintBuffer skinned;
    UintBuffer materials;
    ProxyTlas tlas[2];
};

const uint PROXY_HEADER_FLAGS = 10u;
const uint PROXY_FLAG_CLOSED = 1u;

struct ProxyMeshView {
    UintBuffer topology;
    UintBuffer shape;
    uint tris;
    uint nodes;
    uint vertices;
    float cull;
};

struct ProxyHit {
    float t;
    uint tlas;
    uint instance;
    uint mesh;
    uint tri;
    vec2 bary;
};

struct ProxySurface {
    vec3 position;
    vec3 normal;
    vec3 base;
    float roughness;
    float metallic;
    vec3 emissive;
};

const uint PROXY_STACK = 32u;
const uint PROXY_NODE_WORDS = 16u;
const uint PROXY_BOX_WORDS = 6u;
const float PROXY_BOX_PAD = 0.01;
const uint PROXY_WIDTH = 4u;
const uint PROXY_CHILD_EMPTY = 0u;
const uint PROXY_CHILD_LEAF = 0x80000000u;
const uint PROXY_LEAF_SHIFT = 24u;
const uint PROXY_LEAF_COUNT = 0x7Fu;
const uint PROXY_LEAF_FIRST = 0xFFFFFFu;
const uint PROXY_TRI_WORDS = 2u;
const uint PROXY_VERTEX_WORDS = 4u;
const float PROXY_MISS = 3.0e38;

vec3 proxy_safe_inverse(vec3 p_d) {
    const float eps = 1e-20;
    return 1.0 / vec3(abs(p_d.x) > eps ? p_d.x : (p_d.x >= 0.0 ? eps : -eps), abs(p_d.y) > eps ? p_d.y : (p_d.y >= 0.0 ? eps : -eps), abs(p_d.z) > eps ? p_d.z : (p_d.z >= 0.0 ? eps : -eps));
}

float proxy_box_enter(vec3 p_o, vec3 p_inv, vec3 p_lo, vec3 p_hi, float p_max) {
    const vec3 t0 = (p_lo - p_o) * p_inv;
    const vec3 t1 = (p_hi - p_o) * p_inv;
    const vec3 tn = min(t0, t1);
    const vec3 tf = max(t0, t1);
    const float enter = max(max(tn.x, tn.y), max(tn.z, 0.0));
    const float leave = min(min(tf.x, tf.y), min(tf.z, p_max));
    return enter <= leave ? enter : PROXY_MISS;
}

bool proxy_box(vec3 p_o, vec3 p_inv, vec3 p_lo, vec3 p_hi, float p_max) {
    return proxy_box_enter(p_o, p_inv, p_lo, p_hi, p_max) < PROXY_MISS;
}

vec3 proxy_word_vec3(UintBuffer p_words, uint p_at) {
    return uintBitsToFloat(uvec3(p_words.data[p_at], p_words.data[p_at + 1u], p_words.data[p_at + 2u]));
}

vec3 proxy_vertex_position(UintBuffer p_words, uint p_vertices, uint p_index) {
    return proxy_word_vec3(p_words, p_vertices + p_index * PROXY_VERTEX_WORDS);
}

vec3 proxy_vertex_normal(UintBuffer p_words, uint p_vertices, uint p_index) {
    const vec2 e = unpackSnorm2x16(p_words.data[p_vertices + p_index * PROXY_VERTEX_WORDS + 3u]);
    vec3 v = vec3(e.x, e.y, 1.0 - abs(e.x) - abs(e.y));
    if (v.z < 0.0) v.xy = (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
    return normalize(v);
}

uvec4 proxy_triangle(UintBuffer p_words, uint p_tris, uint p_tri) {
    const uint w0 = p_words.data[p_tris + p_tri * PROXY_TRI_WORDS];
    const uint w1 = p_words.data[p_tris + p_tri * PROXY_TRI_WORDS + 1u];
    return uvec4(w0 & 0xFFFFu, w0 >> 16u, w1 & 0xFFFFu, w1 >> 16u);
}

bool proxy_ray_triangle(vec3 p_o, vec3 p_d, vec3 p_a, vec3 p_b, vec3 p_c, float p_max, float p_cull, out float r_t, out vec2 r_bary) {
    const vec3 e1 = p_b - p_a;
    const vec3 e2 = p_c - p_a;
    const vec3 pv = cross(p_d, e2);
    const float det = dot(e1, pv);
    r_t = 0.0;
    r_bary = vec2(0.0);
    if (abs(det) < 1e-12 || det * p_cull < 0.0) return false;
    const float inv = 1.0 / det;
    const vec3 tv = p_o - p_a;
    const float u = dot(tv, pv) * inv;
    if (u < 0.0 || u > 1.0) return false;
    const vec3 qv = cross(tv, e1);
    const float v = dot(p_d, qv) * inv;
    if (v < 0.0 || u + v > 1.0) return false;
    const float t = dot(e2, qv) * inv;
    if (t <= 0.0 || t >= p_max) return false;
    r_t = t;
    r_bary = vec2(u, v);
    return true;
}

ProxyMeshView proxy_mesh_view(ProxyScene p_scene, uint p_base, uint p_skinned) {
    UintBuffer words = p_scene.geometry.proxies;
    ProxyMeshView v;
    v.topology = words;
    v.tris = p_base + words.data[p_base + 4u];
    v.cull = (words.data[p_base + PROXY_HEADER_FLAGS] & PROXY_FLAG_CLOSED) != 0u ? 1.0 : 0.0;
    if (p_skinned == TRACE_SKINNED_NONE) {
        v.shape = words;
        v.nodes = p_base + words.data[p_base + 3u];
        v.vertices = p_base + words.data[p_base + 5u];
    } else {
        v.shape = p_scene.skinned;
        v.nodes = p_skinned;
        v.vertices = p_skinned + words.data[p_base] * PROXY_NODE_WORDS;
    }
    return v;
}

bool proxy_trace_leaf(ProxyMeshView p_view, vec3 p_o, vec3 p_d, uint p_child, uint p_tlas, uint p_instance, uint p_mesh, bool p_any, inout ProxyHit r_hit) {
    UintBuffer shape = p_view.shape;
    UintBuffer topology = p_view.topology;
    const uint first = p_child & PROXY_LEAF_FIRST;
    const uint count = (p_child >> PROXY_LEAF_SHIFT) & PROXY_LEAF_COUNT;
    bool found = false;
    for (uint t = first; t < first + count; t++) {
        const uvec4 tri = proxy_triangle(topology, p_view.tris, t);
        float th;
        vec2 bary;
        if (proxy_ray_triangle(p_o, p_d, proxy_vertex_position(shape, p_view.vertices, tri.x), proxy_vertex_position(shape, p_view.vertices, tri.y), proxy_vertex_position(shape, p_view.vertices, tri.z), r_hit.t, p_view.cull, th, bary)) {
            r_hit.t = th;
            r_hit.tlas = p_tlas;
            r_hit.instance = p_instance;
            r_hit.mesh = p_mesh;
            r_hit.tri = t;
            r_hit.bary = bary;
            found = true;
            if (p_any) return true;
        }
    }
    return found;
}

vec3 proxy_node_scale(uint p_exponents) {
    return uintBitsToFloat(uvec3(p_exponents & 0xFFu, (p_exponents >> 8u) & 0xFFu, (p_exponents >> 16u) & 0xFFu) << 23u);
}

bool proxy_trace_mesh(ProxyMeshView p_view, vec3 p_o, vec3 p_d, uint p_tlas, uint p_instance, uint p_mesh, bool p_any, inout ProxyHit r_hit) {
    UintBuffer words = p_view.shape;
    const vec3 inv = proxy_safe_inverse(p_d);
    uint stack[PROXY_STACK];
    uint sp = 0u;
    uint node = 0u;
    bool found = false;
    while (true) {
        const uint at = p_view.nodes + node * PROXY_NODE_WORDS;
        const vec3 origin = proxy_word_vec3(words, at);
        const vec3 scale = proxy_node_scale(words.data[at + 3u]);
        const uvec4 lx = (uvec4(words.data[at + 4u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        const uvec4 ly = (uvec4(words.data[at + 5u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        const uvec4 lz = (uvec4(words.data[at + 6u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        const uvec4 hx = (uvec4(words.data[at + 7u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        const uvec4 hy = (uvec4(words.data[at + 8u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        const uvec4 hz = (uvec4(words.data[at + 9u]) >> uvec4(0u, 8u, 16u, 24u)) & 0xFFu;
        uint near_node[PROXY_WIDTH];
        float near_t[PROXY_WIDTH];
        uint inner = 0u;
        for (uint c = 0u; c < PROXY_WIDTH; c++) {
            const uint child = words.data[at + 10u + c];
            if (child == PROXY_CHILD_EMPTY) continue;
            const vec3 pad = scale * PROXY_BOX_PAD;
            const vec3 lo = origin + vec3(lx[c], ly[c], lz[c]) * scale - pad;
            const vec3 hi = origin + vec3(hx[c], hy[c], hz[c]) * scale + pad;
            const float enter = proxy_box_enter(p_o, inv, lo, hi, r_hit.t);
            if (enter >= PROXY_MISS) continue;
            if ((child & PROXY_CHILD_LEAF) != 0u) {
                if (proxy_trace_leaf(p_view, p_o, p_d, child, p_tlas, p_instance, p_mesh, p_any, r_hit)) {
                    found = true;
                    if (p_any) return true;
                }
                continue;
            }
            uint k = inner++;
            while (k > 0u && near_t[k - 1u] < enter) {
                near_t[k] = near_t[k - 1u];
                near_node[k] = near_node[k - 1u];
                k--;
            }
            near_t[k] = enter;
            near_node[k] = child;
        }
        for (uint k = 0u; k < inner; k++) {
            if (sp < PROXY_STACK) stack[sp++] = near_node[k];
        }
        if (sp == 0u) break;
        node = stack[--sp];
    }
    return found;
}

vec3 proxy_to_local(TraceInstance p_inst, vec3 p_p) {
    return vec3(dot(p_inst.rows[0], vec4(p_p, 1.0)), dot(p_inst.rows[1], vec4(p_p, 1.0)), dot(p_inst.rows[2], vec4(p_p, 1.0)));
}

vec3 proxy_dir_to_local(TraceInstance p_inst, vec3 p_d) {
    return vec3(dot(p_inst.rows[0].xyz, p_d), dot(p_inst.rows[1].xyz, p_d), dot(p_inst.rows[2].xyz, p_d));
}

vec3 proxy_normal_to_world(TraceInstance p_inst, vec3 p_n) {
    return normalize(p_inst.rows[0].xyz * p_n.x + p_inst.rows[1].xyz * p_n.y + p_inst.rows[2].xyz * p_n.z);
}

bool proxy_trace_instance(ProxyScene p_scene, uint p_tlas, uint p_index, vec3 p_origin, vec3 p_dir, bool p_any, inout ProxyHit r_hit) {
    const TraceInstance inst = p_scene.tlas[p_tlas].instances.data[p_index];
    if (inst.proxy == PROXY_NONE) return false;
    ProxyMeshView view = proxy_mesh_view(p_scene, inst.proxy, inst.skinned);
    if (determinant(mat3(inst.rows[0].xyz, inst.rows[1].xyz, inst.rows[2].xyz)) < 0.0) view.cull = -view.cull;
    return proxy_trace_mesh(view, proxy_to_local(inst, p_origin), proxy_dir_to_local(inst, p_dir), p_tlas, p_index, inst.mesh_id, p_any, r_hit);
}

bool proxy_trace_tlas(ProxyScene p_scene, uint p_tlas, vec3 p_origin, vec3 p_dir, vec3 p_inv, bool p_any, inout ProxyHit r_hit) {
    const uint count = p_scene.tlas[p_tlas].count;
    if (count == 0u) return false;
    if (count == 1u) return proxy_trace_instance(p_scene, p_tlas, 0u, p_origin, p_dir, p_any, r_hit);
    TlasNodeBuffer nodes = p_scene.tlas[p_tlas].nodes;
    uint stack[PROXY_STACK];
    uint sp = 0u;
    uint node = 0u;
    bool found = false;
    while (true) {
        const TlasNode n = nodes.data[node];
        const float t0 = proxy_box_enter(p_origin, p_inv, n.lo0, n.hi0, r_hit.t);
        const float t1 = proxy_box_enter(p_origin, p_inv, n.lo1, n.hi1, r_hit.t);
        const bool near_first = t0 <= t1;
        const uint c_near = near_first ? n.child0 : n.child1;
        const uint c_far = near_first ? n.child1 : n.child0;
        const float t_near = near_first ? t0 : t1;
        const float t_far = near_first ? t1 : t0;
        uint next = 0xFFFFFFFFu;
        if (t_near < PROXY_MISS) {
            if ((c_near & TLAS_LEAF_BIT) != 0u) {
                if (proxy_trace_instance(p_scene, p_tlas, c_near & ~TLAS_LEAF_BIT, p_origin, p_dir, p_any, r_hit)) {
                    found = true;
                    if (p_any) return true;
                }
            } else {
                next = c_near;
            }
        }
        if (t_far < r_hit.t) {
            if ((c_far & TLAS_LEAF_BIT) != 0u) {
                if (proxy_trace_instance(p_scene, p_tlas, c_far & ~TLAS_LEAF_BIT, p_origin, p_dir, p_any, r_hit)) {
                    found = true;
                    if (p_any) return true;
                }
            } else if (next == 0xFFFFFFFFu) {
                next = c_far;
            } else if (sp < PROXY_STACK) {
                stack[sp++] = c_far;
            }
        }
        if (next != 0xFFFFFFFFu) {
            node = next;
            continue;
        }
        if (sp == 0u) break;
        node = stack[--sp];
    }
    return found;
}

bool proxy_trace(ProxyScene p_scene, vec3 p_origin, vec3 p_dir, float p_max, bool p_any, out ProxyHit r_hit) {
    r_hit.t = p_max;
    r_hit.tlas = 0u;
    r_hit.instance = 0u;
    r_hit.mesh = 0u;
    r_hit.tri = 0u;
    r_hit.bary = vec2(0.0);
    const vec3 inv = proxy_safe_inverse(p_dir);
    bool found = proxy_trace_tlas(p_scene, 0u, p_origin, p_dir, inv, p_any, r_hit);
    if (found && p_any) return true;
    if (proxy_trace_tlas(p_scene, 1u, p_origin, p_dir, inv, p_any, r_hit)) found = true;
    return found;
}

ProxySurface proxy_surface(ProxyScene p_scene, vec3 p_origin, vec3 p_dir, ProxyHit p_hit) {
    ProxySurface s;
    const TraceInstance inst = p_scene.tlas[p_hit.tlas].instances.data[p_hit.instance];
    const Mesh mesh = p_scene.geometry.meshes.data[p_hit.mesh];
    ProxyMeshView view = proxy_mesh_view(p_scene, inst.proxy, inst.skinned);
    UintBuffer shape = view.shape;
    const uvec4 tri = proxy_triangle(view.topology, view.tris, p_hit.tri);
    const vec3 w = vec3(1.0 - p_hit.bary.x - p_hit.bary.y, p_hit.bary.x, p_hit.bary.y);
    const vec3 local_n = proxy_vertex_normal(shape, view.vertices, tri.x) * w.x + proxy_vertex_normal(shape, view.vertices, tri.y) * w.y + proxy_vertex_normal(shape, view.vertices, tri.z) * w.z;
    vec3 n = proxy_normal_to_world(inst, local_n);
    if (dot(n, p_dir) > 0.0) n = -n;
    s.position = p_origin + p_dir * p_hit.t;
    s.normal = n;

    const uint slot = tri.w;
    const uint material_index = (inst.slot_base == 0u || slot >= mesh.slot_count) ? MATERIAL_DEFAULT : slot_material(p_scene.geometry.slot_table.data[inst.slot_base + slot]);
    const uint at = material_index * 4u;
    const vec2 w0 = unpackHalf2x16(p_scene.materials.data[at]);
    const vec2 w1 = unpackHalf2x16(p_scene.materials.data[at + 1u]);
    const vec2 w2 = unpackHalf2x16(p_scene.materials.data[at + 2u]);
    const vec2 w3 = unpackHalf2x16(p_scene.materials.data[at + 3u]);
    const vec3 tint = srgb_to_linear(unpackUnorm4x8(inst.tint).rgb);
    s.base = tint * vec3(w0, w1.x);
    s.roughness = w1.y;
    s.metallic = w3.y;
    s.emissive = vec3(w2, w3.x);
    return s;
}

#endif
