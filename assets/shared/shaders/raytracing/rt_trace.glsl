#ifndef RT_TRACE_GLSL
#define RT_TRACE_GLSL

const float RAY_FAR = 256.0;
const float RAY_BIAS = 0.02;
const float RAY_BIAS_DISTANCE = 0.0005;
const float TEXTURE_LOD_BIAS = 1.0;
const float CONE_COS_MIN = 0.1;
const float PI = 3.14159265359;
const float RAY_TMIN = 0.05;
const float RAY_TMIN_DISTANCE = 0.006;

float g_tmin = 0.0;
float g_cone_width = 0.0;
float g_cone_spread = -1.0;


uint hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

float rand(inout uint r_state) {
    r_state = hash(r_state);
    return float(r_state >> 8u) * (1.0 / 16777216.0);
}

vec3 cosine_dir(vec3 p_n, float p_u, float p_v) {
    const float phi = 2.0 * PI * p_u;
    const float r = sqrt(p_v);
    const vec3 local = vec3(r * cos(phi), r * sin(phi), sqrt(max(1.0 - p_v, 0.0)));
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * local.x + b * local.y + p_n * local.z);
}

#ifdef RT_HARDWARE

bool trace_mesh(vec3 p_o, vec3 p_d, float p_tmax, bool p_any, out RtHit r_hit) {
    r_hit = RtHit(p_tmax, RT_NONE, 0u, vec2(0.0));
    const uint64_t tlas = uint64_t(pc.scene.tlas.x) | (uint64_t(pc.scene.tlas.y) << 32ul);
    rayQueryEXT rq;
    const uint flags = gl_RayFlagsOpaqueEXT | (p_any ? gl_RayFlagsTerminateOnFirstHitEXT : 0u);
    rayQueryInitializeEXT(rq, accelerationStructureEXT(tlas), flags, 0xFFu, p_o, g_tmin, p_d, p_tmax);
    while (rayQueryProceedEXT(rq)) {}
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionTriangleEXT) return false;
    r_hit.t = rayQueryGetIntersectionTEXT(rq, true);
    r_hit.instance = uint(rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true));
    r_hit.tri = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
    r_hit.bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
    return true;
}

#else

bool trace_blas(uint p_instance, vec3 p_o, vec3 p_d, bool p_any, inout RtHit r_hit) {
    RtInstance inst = pc.scene.instances.data[p_instance];
    const vec3 o = rt_point(inst.world_to_object, p_o);
    const vec3 d = rt_vector(inst.world_to_object, p_d);
    const vec3 inv_d = rt_inverse_dir(d);
    uint stack[RT_BLAS_STACK];
    uint sp = 0u;
    stack[sp++] = 0u;
    bool found = false;
    while (sp > 0u) {
        const RtNode n = inst.nodes.data[stack[--sp]];
        const vec3 scale = rt_scale(n);
        uint near_child[RT_WIDTH];
        float near_t[RT_WIDTH];
        uint hits = 0u;
        for (uint s = 0u; s < RT_WIDTH; s++) {
            if (n.child[s] == RT_NONE) continue;
            float tn;
            vec3 blo, bhi;
            rt_child_box(n, scale, s, blo, bhi);
            if (!rt_box(o, inv_d, blo, bhi, r_hit.t, tn)) continue;
            const uint count = rt_count(n, s);
            if (count > 0u) {
                for (uint t = n.child[s]; t < n.child[s] + count; t++) {
                    const vec3 p0 = rt_vertex(inst, rt_index(inst, t * 3u));
                    const vec3 p1 = rt_vertex(inst, rt_index(inst, t * 3u + 1u));
                    const vec3 p2 = rt_vertex(inst, rt_index(inst, t * 3u + 2u));
                    float th;
                    vec2 b;
                    if (rt_triangle(o, d, p0, p1, p2, r_hit.t, th, b) && th > g_tmin) {
                        r_hit = RtHit(th, p_instance, t, b);
                        found = true;
                        if (p_any) return true;
                    }
                }
            } else if (p_any) {
                near_child[hits++] = n.child[s];
            } else {
                uint k = hits++;
                while (k > 0u && near_t[k - 1u] < tn) {
                    near_t[k] = near_t[k - 1u];
                    near_child[k] = near_child[k - 1u];
                    k--;
                }
                near_t[k] = tn;
                near_child[k] = n.child[s];
            }
        }
        for (uint k = 0u; k < hits; k++) {
            if (sp < RT_BLAS_STACK) stack[sp++] = near_child[k];
        }
    }
    return found;
}

bool trace_tree(uint p_root, vec3 p_o, vec3 p_d, vec3 p_inv_d, bool p_any, inout RtHit r_hit) {
    if (p_root == RT_NONE) return false;
    uint stack[RT_TLAS_STACK];
    uint sp = 0u;
    stack[sp++] = p_root;
    bool found = false;
    while (sp > 0u) {
        const RtNode n = pc.scene.nodes.data[stack[--sp]];
        const vec3 scale = rt_scale(n);
        uint near_child[RT_WIDTH];
        float near_t[RT_WIDTH];
        uint hits = 0u;
        for (uint s = 0u; s < RT_WIDTH; s++) {
            if (n.child[s] == RT_NONE) continue;
            float tn;
            vec3 blo, bhi;
            rt_child_box(n, scale, s, blo, bhi);
            if (!rt_box(p_o, p_inv_d, blo, bhi, r_hit.t, tn)) continue;
            const uint count = rt_count(n, s);
            if (count > 0u) {
                for (uint i = n.child[s]; i < n.child[s] + count; i++) {
                    if (trace_blas(pc.scene.order.data[i], p_o, p_d, p_any, r_hit)) {
                        found = true;
                        if (p_any) return true;
                    }
                }
            } else if (p_any) {
                near_child[hits++] = n.child[s];
            } else {
                uint k = hits++;
                while (k > 0u && near_t[k - 1u] < tn) {
                    near_t[k] = near_t[k - 1u];
                    near_child[k] = near_child[k - 1u];
                    k--;
                }
                near_t[k] = tn;
                near_child[k] = n.child[s];
            }
        }
        for (uint k = 0u; k < hits; k++) {
            if (sp < RT_TLAS_STACK) stack[sp++] = near_child[k];
        }
    }
    return found;
}

bool trace_mesh(vec3 p_o, vec3 p_d, float p_tmax, bool p_any, out RtHit r_hit) {
    r_hit = RtHit(p_tmax, RT_NONE, 0u, vec2(0.0));
    const vec3 inv_d = rt_inverse_dir(p_d);
    bool found = trace_tree(pc.scene.static_root, p_o, p_d, inv_d, p_any, r_hit);
    if (found && p_any) return true;
    found = trace_tree(pc.scene.dynamic_root, p_o, p_d, inv_d, p_any, r_hit) || found;
    return found;
}

#endif

const uint RT_TERRAIN_HIT = 0xFFFFFFFEu;
const uint TERRAIN_MAX_STEPS = 96u;
const uint TERRAIN_REFINE = 6u;
const float TERRAIN_STEP_SCALE = 0.04;
const vec3 TERRAIN_RT_ALBEDO = vec3(1.0);

bool terrain_present() {
    return any(notEqual(uvec2(pc.terrain), uvec2(0u))) && pc.terrain.height_scale > 0.0;
}

float terrain_world_height(vec3 p_world) {
    float step;
    const vec2 s = (p_world.xz - pc.terrain.origin_spacing.xz) / pc.terrain.origin_spacing.w;
    return pc.terrain.origin_spacing.y + terrain_height(pc.terrain, s, step);
}

bool trace_terrain(vec3 p_o, vec3 p_d, float p_tmin, float p_tmax, out float r_t) {
    r_t = p_tmax;
    if (!terrain_present()) return false;
    const float spacing = pc.terrain.origin_spacing.w;
    const vec3 origin = pc.terrain.origin_spacing.xyz;
    const vec3 lo = vec3(origin.x, origin.y + pc.terrain.height_min, origin.z);
    const vec3 hi = vec3(origin.x + float(pc.terrain.samples_x - 1u) * spacing, lo.y + 65535.0 * pc.terrain.height_scale, origin.z + float(pc.terrain.samples_y - 1u) * spacing);
    const vec3 inv_d = rt_inverse_dir(p_d);
    const vec3 ta = (lo - p_o) * inv_d;
    const vec3 tb = (hi - p_o) * inv_d;
    const vec3 tn = min(ta, tb);
    const vec3 tf = max(ta, tb);
    const float t0 = max(max(max(tn.x, tn.y), tn.z), p_tmin);
    const float t1 = min(min(min(tf.x, tf.y), tf.z), p_tmax);
    if (t0 >= t1) return false;

    float tp = t0;
    vec3 pp = p_o + p_d * tp;
    if (pp.y - terrain_world_height(pp) < 0.0) return false;
    float tc = tp;
    for (uint i = 0u; i < TERRAIN_MAX_STEPS && tc < t1; i++) {
        tc = min(tc + max(spacing * 0.5, tc * TERRAIN_STEP_SCALE), t1);
        const vec3 pc_point = p_o + p_d * tc;
        if (pc_point.y - terrain_world_height(pc_point) < 0.0) {
            float a = tp;
            float b = tc;
            for (uint r = 0u; r < TERRAIN_REFINE; r++) {
                const float m = 0.5 * (a + b);
                const vec3 pm = p_o + p_d * m;
                if (pm.y - terrain_world_height(pm) < 0.0) b = m;
                else a = m;
            }
            r_t = b;
            return true;
        }
        tp = tc;
    }
    return false;
}

bool trace(vec3 p_o, vec3 p_d, float p_tmax, bool p_any, out RtHit r_hit) {
    bool found = trace_mesh(p_o, p_d, p_tmax, p_any, r_hit);
    if (found && p_any) return true;
    float t;
    if (trace_terrain(p_o, p_d, g_tmin, found ? r_hit.t : p_tmax, t)) {
        r_hit = RtHit(t, RT_TERRAIN_HIT, 0u, vec2(0.0));
        found = true;
    }
    return found;
}

bool trace_min(vec3 p_o, vec3 p_d, float p_tmin, float p_tmax, bool p_any, out RtHit r_hit) {
    g_tmin = p_tmin;
    const bool found = trace(p_o, p_d, p_tmax, p_any, r_hit);
    g_tmin = 0.0;
    return found;
}

float ray_tmin(vec3 p_position) {
    return RAY_TMIN + RAY_TMIN_DISTANCE * distance(p_position, pc.camera.position.xyz);
}

struct Surface {
    vec3 position;
    vec3 normal;
    vec3 albedo;
    vec3 base;
    float roughness;
    float metallic;
    bool back;
};

vec3 safe_normalize(vec3 p_v, vec3 p_fallback) {
    const float l = dot(p_v, p_v);
    return l > 1e-30 ? p_v * inversesqrt(l) : p_fallback;
}

vec3 decode_normal(uint p_packed) {
    const vec2 f = vec2(float(int(p_packed << 16u) >> 16), float(int(p_packed) >> 16)) * (1.0 / 32767.0);
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    const float t = clamp(-n.z, 0.0, 1.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

vec2 decode_uv(uint p_packed, vec2 p_min, vec2 p_extent) {
    return p_min + vec2(float(p_packed & 0xFFFFu), float(p_packed >> 16u)) * (1.0 / 65535.0) * p_extent;
}

Surface surface(vec3 p_o, vec3 p_d, RtHit p_hit) {
    if (p_hit.instance == RT_TERRAIN_HIT) {
        Surface t;
        t.position = p_o + p_d * p_hit.t;
        const vec3 tn = terrain_normal(pc.terrain, t.position);
        t.normal = dot(tn, p_d) > 0.0 ? -tn : tn;
        t.albedo = TERRAIN_RT_ALBEDO;
        t.base = TERRAIN_RT_ALBEDO;
        t.roughness = 1.0;
        t.metallic = 0.0;
        t.back = false;
        return t;
    }
    RtInstance inst = pc.scene.instances.data[p_hit.instance];
    RtMesh mesh = pc.scene.meshes.data[inst.mesh];
    const uint i0 = rt_index(inst, p_hit.tri * 3u);
    const uint i1 = rt_index(inst, p_hit.tri * 3u + 1u);
    const uint i2 = rt_index(inst, p_hit.tri * 3u + 2u);
    const vec3 w = vec3(1.0 - p_hit.bary.x - p_hit.bary.y, p_hit.bary.x, p_hit.bary.y);

    Surface s;
    s.position = p_o + p_d * p_hit.t;
    const vec3 p0 = rt_vertex(inst, i0);
    const vec3 p1 = rt_vertex(inst, i1);
    const vec3 p2 = rt_vertex(inst, i2);
    const vec3 ng = safe_normalize(rt_normal_to_world(inst.world_to_object, cross(p1 - p0, p2 - p0)), -p_d);
    vec3 n = ng;
    if ((inst.flags & RT_INSTANCE_SKINNED) == 0u) {
        const vec3 local = (decode_normal(mesh.attributes.data[i0].x) * w.x + decode_normal(mesh.attributes.data[i1].x) * w.y + decode_normal(mesh.attributes.data[i2].x) * w.z) * mesh.half_extent;
        n = safe_normalize(rt_normal_to_world(inst.world_to_object, local), ng);
    }
    s.back = dot(ng, p_d) > 0.0;
    s.normal = dot(n, p_d) > 0.0 ? -n : n;

    const uint slot = rt_slot(mesh, inst.tri_first + p_hit.tri);
    const uint entry = inst.slot_base == 0u ? 0u : pc.geometry.slot_table.data[inst.slot_base + slot];
    const Material m = pc.geometry.materials.data[slot_material(entry)];
    s.base = srgb_to_linear(unpackUnorm4x8(inst.tint).rgb) * srgb_to_linear(unpackUnorm4x8(m.color).rgb);
    s.roughness = material_roughness(m);
    s.metallic = material_metallic(m);
    if (material_two_sided(m)) s.back = false;
    if (m.base_tex != TEXTURE_NONE) {
        const vec2 uv0 = decode_uv(mesh.attributes.data[i0].y, mesh.uv_min, mesh.uv_extent);
        const vec2 uv1 = decode_uv(mesh.attributes.data[i1].y, mesh.uv_min, mesh.uv_extent);
        const vec2 uv2 = decode_uv(mesh.attributes.data[i2].y, mesh.uv_min, mesh.uv_extent);
        const vec2 uv = uv0 * w.x + uv1 * w.y + uv2 * w.z;
        float lod = max(log2(max(p_hit.t, 1e-3)) + TEXTURE_LOD_BIAS, 0.0);
        if (g_cone_spread >= 0.0) {
            const vec2 texels = vec2(textureSize(sampler2D(u_textures[nonuniformEXT(m.base_tex)], u_samplers[pc.sampler_index]), 0));
            const vec2 d1 = (uv1 - uv0) * texels;
            const vec2 d2 = (uv2 - uv0) * texels;
            const float texel_area = abs(d1.x * d2.y - d1.y * d2.x);
            const float world_area = length(cross(rt_vector(inst.object_to_world, p1 - p0), rt_vector(inst.object_to_world, p2 - p0)));
            const float width = g_cone_width + g_cone_spread * p_hit.t;
            lod = max(0.5 * log2(max(texel_area, 1e-8) / max(world_area, 1e-12)) + log2(max(width, 1e-6) / max(abs(dot(ng, p_d)), CONE_COS_MIN)), 0.0);
        }
        s.base *= textureLod(sampler2D(u_textures[nonuniformEXT(m.base_tex)], u_samplers[pc.sampler_index]), uv, lod).rgb;
    }
    s.albedo = s.base * (1.0 - s.metallic);
    return s;
}

vec3 sun_light(vec3 p_position, vec3 p_normal, vec3 p_albedo) {
    const vec3 l = -pc.light.direction;
    const float n_dot_l = dot(p_normal, l);
    if (n_dot_l <= 0.0) return vec3(0.0);
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, pc.camera.position.xyz);
    RtHit hit;
    if (trace_min(p_position + p_normal * bias, l, ray_tmin(p_position), RAY_FAR, true, hit)) return vec3(0.0);
    return p_albedo / PI * pc.light.illuminance * n_dot_l;
}

#endif
