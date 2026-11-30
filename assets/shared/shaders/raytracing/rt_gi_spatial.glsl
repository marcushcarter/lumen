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
#include "common/terrain.glsl"
#include "raytracing/rt_common.glsl"
#include "raytracing/rt_gi_common.glsl"
#include "raytracing/rt_gi_restir.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0) uniform texture2D u_textures[];
layout(set = 0, binding = 2) uniform sampler u_samplers[];
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D u_storage_rgba16f[];

layout(push_constant, scalar) uniform Push {
    RtSceneBuffer scene;
    CameraBuffer camera;
    DirectLightBuffer light;
    GeometryBuffer geometry;
    TerrainBuffer terrain;
    GiReservoirBuffer reservoirs;
    uint guide_index;
    uint out_slot;
    uint sampler_index;
    uint frame;
    uint stride;
    ivec2 full_size;
    ivec2 quarter_size;
} pc;

#include "raytracing/rt_trace.glsl"

const uint NEIGHBORS = 4u;
const float RADIUS = 5.0;
const float PLANE_TOLERANCE = 0.05;
const float NORMAL_TOLERANCE = 0.9;
const float GOLDEN = 2.39996323;

void main() {
    const ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(q, pc.quarter_size))) return;

    const vec4 guide = texelFetch(u_textures[pc.guide_index], q, 0);
    if (guide.x == GI_DEPTH_SKY) {
        imageStore(u_storage_rgba16f[pc.out_slot], q, vec4(0.0, 0.0, 0.0, -1.0));
        return;
    }
    const vec3 n = gbuffer_decode_normal(guide.yz);
    const mat4 inv_vp = pc.camera.inv_view_proj;
    const vec3 cam = pc.camera.position.xyz;
    const vec3 pos = gi_world_position(inv_vp, cam, gi_guide_pixel(q, guide.w, pc.full_size), guide.x, pc.full_size);

    uint seed = hash(uint(q.y * pc.quarter_size.x + q.x) * 7919u ^ hash(pc.frame * 3301u + 5u));
    const float angle = rand(seed) * 6.28318530718;

    float w_sum = 0.0;
    float m_sum = 0.0;
    float target = 0.0;
    vec3 radiance = vec3(0.0);
    GiReservoir chosen = gi_res_empty();
    bool chosen_fresh = false;
    vec3 center_value = vec3(0.0);
    for (uint i = 0u; i <= NEIGHBORS; i++) {
        ivec2 t = q;
        if (i > 0u) {
            const float a = angle + float(i) * GOLDEN;
            const float r = RADIUS * sqrt((float(i) - 0.5 + rand(seed) * 0.5) / float(NEIGHBORS));
            t = q + ivec2(round(vec2(cos(a), sin(a)) * r));
            if (t == q || any(lessThan(t, ivec2(0))) || any(greaterThanEqual(t, pc.quarter_size))) continue;
            const vec4 g = texelFetch(u_textures[pc.guide_index], t, 0);
            if (g.x == GI_DEPTH_SKY) continue;
            if (dot(gbuffer_decode_normal(g.yz), n) < NORMAL_TOLERANCE) continue;
            const vec3 tp = gi_world_position(inv_vp, cam, gi_guide_pixel(t, g.w, pc.full_size), g.x, pc.full_size);
            if (gi_plane_weight(pos, n, tp, guide.x, PLANE_TOLERANCE) <= 0.0) continue;
        }
        const GiReservoir c = pc.reservoirs.data[uint(t.y) * pc.stride + uint(t.x)];
        if (c.M <= 0.0) continue;
        if (i > 0u && abs(dot(n, c.origin - pos)) > guide.x * PLANE_TOLERANCE) continue;
        const vec3 l = gi_res_radiance(c);
        const float pt = gi_res_target(l, gi_res_direction(c, pos), n);
        const float j = gi_res_jacobian(c, pos);
        if (j <= 0.0) continue;
        const float w = pt * c.W * c.M * j;
        const bool fresh = i == 0u && (gi_res_info(c) & GI_RES_AGE_MASK) == 0u;
        if (fresh) center_value = l * max(dot(gi_res_direction(c, pos), n), 0.0) / PI * c.W * j;
        m_sum += c.M;
        if (!(w > 0.0) || isinf(w)) continue;
        w_sum += w;
        if (rand(seed) * w_sum < w) {
            chosen = c;
            chosen_fresh = fresh;
            target = pt;
            radiance = l;
        }
    }

    if (m_sum <= 0.0) {
        imageStore(u_storage_rgba16f[pc.out_slot], q, vec4(0.0, 0.0, 0.0, -1.0));
        return;
    }
    vec3 value = vec3(0.0);
    if (target > 0.0) {
        const vec3 dir = gi_res_direction(chosen, pos);
        const bool sky = (gi_res_info(chosen) & GI_RES_SKY) != 0u;
        const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(pos, cam);
        const vec3 o = pos + n * bias;
        const float dist = sky ? RAY_FAR : distance(o, chosen.hit);
        const float tmax = sky ? RAY_FAR : dist - max(ray_tmin(chosen.hit), dist * 0.02);
        RtHit hit;
        const bool visible = chosen_fresh || tmax <= ray_tmin(pos) || !trace_min(o, dir, ray_tmin(pos), tmax, true, hit);
        if (visible) {
            const float W = w_sum / (m_sum * target);
            value = radiance * max(dot(dir, n), 0.0) / PI * W;
        } else {
            value = center_value;
        }
    }
    if (any(isnan(value)) || any(isinf(value))) value = vec3(0.0);
    imageStore(u_storage_rgba16f[pc.out_slot], q, vec4(value, 1.0));
}
