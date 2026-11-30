#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require
#ifdef RT_HARDWARE
#extension GL_EXT_ray_query : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#endif

#include "common/geometry.glsl"
#include "common/camera.glsl"
#include "common/direct_light.glsl"
#include "common/gbuffer.glsl"
#include "common/color.glsl"
#include "common/tonemap.glsl"
#include "common/sky.glsl"
#include "raytracing/rt_common.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0) uniform texture2D u_textures[];
layout(set = 0, binding = 2) uniform sampler u_samplers[];
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D u_storage_rgba16f[];
layout(set = 0, binding = 1, rgba32f) uniform image2D u_storage_rgba32f[];

layout(push_constant, scalar) uniform Push {
    RtSceneBuffer scene;
    CameraBuffer camera;
    DirectLightBuffer light;
    GeometryBuffer geometry;
    uint depth_index;
    uint normal_index;
    uint albedo_index;
    uint history_slot;
    uint out_slot;
    uint sampler_index;
    uint frame;
    uint flags;
    uint width;
    uint height;
} pc;

const uint FLAG_RESET = 1u << 0u;
const uint BOUNCES = 2u;
const float HISTORY_MAX = 64.0;
const float RAY_FAR = 256.0;
const float RAY_BIAS = 0.02;
const float RAY_BIAS_DISTANCE = 0.0005;
const float TEXTURE_LOD_BIAS = 1.0;
const float RADIANCE_MAX = 64.0;
const float PI = 3.14159265359;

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

bool trace(vec3 p_o, vec3 p_d, float p_tmax, bool p_any, out RtHit r_hit) {
    r_hit = RtHit(p_tmax, RT_NONE, 0u, vec2(0.0));
    const uint64_t tlas = uint64_t(pc.scene.tlas.x) | (uint64_t(pc.scene.tlas.y) << 32ul);
    rayQueryEXT rq;
    const uint flags = gl_RayFlagsOpaqueEXT | (p_any ? gl_RayFlagsTerminateOnFirstHitEXT : 0u);
    rayQueryInitializeEXT(rq, accelerationStructureEXT(tlas), flags, 0xFFu, p_o, 0.0, p_d, p_tmax);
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
                    if (rt_triangle(o, d, p0, p1, p2, r_hit.t, th, b)) {
                        r_hit = RtHit(th, p_instance, t, b);
                        found = true;
                        if (p_any) return true;
                    }
                }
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

bool trace(vec3 p_o, vec3 p_d, float p_tmax, bool p_any, out RtHit r_hit) {
    r_hit = RtHit(p_tmax, RT_NONE, 0u, vec2(0.0));
    const vec3 inv_d = rt_inverse_dir(p_d);
    bool found = trace_tree(pc.scene.static_root, p_o, p_d, inv_d, p_any, r_hit);
    if (found && p_any) return true;
    found = trace_tree(pc.scene.dynamic_root, p_o, p_d, inv_d, p_any, r_hit) || found;
    return found;
}

#endif

struct Surface {
    vec3 position;
    vec3 normal;
    vec3 albedo;
};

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
    RtInstance inst = pc.scene.instances.data[p_hit.instance];
    RtMesh mesh = pc.scene.meshes.data[inst.mesh];
    const uint i0 = rt_index(inst, p_hit.tri * 3u);
    const uint i1 = rt_index(inst, p_hit.tri * 3u + 1u);
    const uint i2 = rt_index(inst, p_hit.tri * 3u + 2u);
    const vec3 w = vec3(1.0 - p_hit.bary.x - p_hit.bary.y, p_hit.bary.x, p_hit.bary.y);

    Surface s;
    s.position = p_o + p_d * p_hit.t;
    vec3 n;
    if ((inst.flags & RT_INSTANCE_SKINNED) != 0u) {
        const vec3 p0 = rt_vertex(inst, i0);
        const vec3 p1 = rt_vertex(inst, i1);
        const vec3 p2 = rt_vertex(inst, i2);
        n = cross(p1 - p0, p2 - p0);
    } else {
        n = (decode_normal(mesh.attributes.data[i0].x) * w.x + decode_normal(mesh.attributes.data[i1].x) * w.y + decode_normal(mesh.attributes.data[i2].x) * w.z) * mesh.half_extent;
    }
    n = normalize(rt_normal_to_world(inst.world_to_object, n));
    s.normal = dot(n, p_d) > 0.0 ? -n : n;

    const uint slot = rt_slot(mesh, inst.tri_first + p_hit.tri);
    const uint entry = inst.slot_base == 0u ? 0u : pc.geometry.slot_table.data[inst.slot_base + slot];
    const Material m = pc.geometry.materials.data[slot_material(entry)];
    s.albedo = srgb_to_linear(unpackUnorm4x8(m.color).rgb);
    if (m.base_tex != TEXTURE_NONE) {
        const vec2 uv = decode_uv(mesh.attributes.data[i0].y, mesh.uv_min, mesh.uv_extent) * w.x + decode_uv(mesh.attributes.data[i1].y, mesh.uv_min, mesh.uv_extent) * w.y + decode_uv(mesh.attributes.data[i2].y, mesh.uv_min, mesh.uv_extent) * w.z;
        const float lod = max(log2(max(p_hit.t, 1e-3)) + TEXTURE_LOD_BIAS, 0.0);
        s.albedo *= textureLod(sampler2D(u_textures[nonuniformEXT(m.base_tex)], u_samplers[pc.sampler_index]), uv, lod).rgb;
    }
    return s;
}

vec3 sun_light(vec3 p_position, vec3 p_normal, vec3 p_albedo) {
    const vec3 l = -pc.light.direction;
    const float n_dot_l = dot(p_normal, l);
    if (n_dot_l <= 0.0) return vec3(0.0);
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, pc.camera.position.xyz);
    RtHit hit;
    if (trace(p_position + p_normal * bias, l, RAY_FAR, true, hit)) return vec3(0.0);
    return p_albedo / PI * pc.light.illuminance * n_dot_l;
}

void main() {
    const ivec2 p = ivec2(gl_GlobalInvocationID.xy);
    if (p.x >= int(pc.width) || p.y >= int(pc.height)) return;

    const vec2 ndc = (vec2(p) + 0.5) * (2.0 / vec2(pc.width, pc.height)) - 1.0;
    const float depth = texelFetch(u_textures[pc.depth_index], p, 0).r;
    const vec3 to_sun = -pc.light.direction;

    vec3 color;
    if (depth == 0.0) {
        const vec4 h = pc.camera.inv_view_proj * vec4(ndc, 1.0, 1.0);
        const vec3 dir = normalize(h.xyz / h.w - pc.camera.position.xyz);
        color = sky_radiance(dir, to_sun, pc.light.angular_radius, true);
    } else {
        const vec4 h = pc.camera.inv_view_proj * vec4(ndc, depth, 1.0);
        vec3 position = h.xyz / h.w;
        vec3 normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);
        const vec3 albedo = srgb_to_linear(texelFetch(u_textures[pc.albedo_index], p, 0).rgb);
        uint seed = hash(uint(p.x) * 1973u + uint(p.y) * 9277u + pc.frame * 26699u);

        color = sun_light(position, normal, albedo);
        vec3 throughput = albedo;
        for (uint bounce = 0u; bounce < BOUNCES; bounce++) {
            const vec3 dir = cosine_dir(normal, rand(seed), rand(seed));
            const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(position, pc.camera.position.xyz);
            const vec3 origin = position + normal * bias;
            RtHit hit;
            if (!trace(origin, dir, RAY_FAR, false, hit)) {
                color += throughput * sky_radiance(dir, to_sun, pc.light.angular_radius, false);
                break;
            }
            const Surface s = surface(origin, dir, hit);
            color += min(throughput * sun_light(s.position, s.normal, s.albedo), vec3(RADIANCE_MAX));
            throughput *= s.albedo;
            position = s.position;
            normal = s.normal;
        }
    }

    vec4 history = (pc.flags & FLAG_RESET) != 0u ? vec4(0.0) : imageLoad(u_storage_rgba32f[pc.history_slot], p);
    const float count = min(history.a + 1.0, HISTORY_MAX);
    const vec3 accum = mix(history.rgb, color, 1.0 / count);
    imageStore(u_storage_rgba32f[pc.history_slot], p, vec4(accum, count));
    imageStore(u_storage_rgba16f[pc.out_slot], p, display_output(accum * pc.camera.pre_exposure, p));
}
