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
#include "common/sky.glsl"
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
    GiCache cache;
    TerrainBuffer terrain;
    GiReservoirBuffer reservoirs;
    GiReservoirBuffer prev_reservoirs;
    uint depth_index;
    uint normal_index;
    uint guide_slot;
    uint prev_guide_index;
    uint motion_index;
    uint sampler_index;
    uint frame;
    uint flags;
    ivec2 full_size;
    ivec2 quarter_size;
} pc;

#include "raytracing/rt_trace.glsl"

const uint FLAG_HISTORY = 1u << 0u;
const float GI_LUMINANCE_MAX = 8.0;
const vec2 R2 = vec2(0.7548776662, 0.5698402910);
const uint ORDER[16] = uint[16](0u, 10u, 2u, 8u, 5u, 15u, 7u, 13u, 1u, 11u, 3u, 9u, 4u, 14u, 6u, 12u);
const uint GUIDE_ORDER[16] = uint[16](5u, 10u, 6u, 9u, 1u, 4u, 2u, 7u, 8u, 13u, 11u, 14u, 0u, 3u, 12u, 15u);
const float M_CAP = 8.0;
const uint MAX_AGE = 12u;
const float DEPTH_TOLERANCE = 0.1;
const float NORMAL_TOLERANCE = 0.8;
const float PLANE_TOLERANCE = 0.05;

vec3 clamp_luminance(vec3 p_radiance) {
    if (any(isnan(p_radiance)) || any(isinf(p_radiance))) return vec3(0.0);
    const vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, GI_RES_LUMA);
    return l > GI_LUMINANCE_MAX ? r * (GI_LUMINANCE_MAX / l) : r;
}

vec3 reshade(GiReservoir p_r) {
    const uint info = gi_res_info(p_r);
    if ((info & GI_RES_BACK) != 0u) return vec3(0.0);
    if ((info & GI_RES_SKY) != 0u) return clamp_luminance(sky_radiance(p_r.hit, -pc.light.direction, pc.light.angular_radius, false));
    const vec3 n = gi_res_normal(p_r);
    const vec3 albedo = gi_res_albedo(p_r);
    return clamp_luminance(sun_light(p_r.hit, n, albedo) + min(albedo, vec3(GI_BOUNCE_ALBEDO_MAX)) * gi_cache_read(pc.cache, p_r.hit, n, pc.camera.position.xyz));
}

void main() {
    const ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(q, pc.quarter_size))) return;
    const uint index = uint(q.y * pc.quarter_size.x + q.x);

    ivec2 pg = min(q * 4 + ivec2(1, 1), pc.full_size - 1);
    float dg = 0.0;
    for (uint i = 0u; i < 16u && dg == 0.0; i++) {
        const ivec2 t = min(q * 4 + ivec2(GUIDE_ORDER[i] & 3u, GUIDE_ORDER[i] >> 2u), pc.full_size - 1);
        const float d = texelFetch(u_textures[pc.depth_index], t, 0).r;
        if (d != 0.0) {
            dg = d;
            pg = t;
        }
    }
    const vec2 ng = texelFetch(u_textures[pc.normal_index], pg, 0).rg;
    imageStore(u_storage_rgba16f[pc.guide_slot], q, vec4(gi_linear_depth(dg, pc.camera.near_z, pc.camera.far_z), ng, float((pg.y - q.y * 4) * 4 + (pg.x - q.x * 4))));

    const uint cell = ORDER[(pc.frame + hash(uint(q.x) * 73856093u ^ uint(q.y) * 19349663u)) & 15u];
    const ivec2 p = min(q * 4 + ivec2(cell & 3u, cell >> 2u), pc.full_size - 1);
    const float depth = texelFetch(u_textures[pc.depth_index], p, 0).r;
    if (depth == 0.0) {
        pc.reservoirs.data[index] = gi_res_empty();
        return;
    }

    const vec2 ndc = (vec2(p) + 0.5) * (2.0 / vec2(pc.full_size)) - 1.0;
    const vec4 h = pc.camera.inv_view_proj * vec4(ndc, depth, 1.0);
    const vec3 world = h.xyz / h.w;
    const vec3 normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);
    const vec3 camera = pc.camera.position.xyz;
    const float linear = gi_linear_depth(depth, pc.camera.near_z, pc.camera.far_z);

    uint seed = hash(uint(q.x) * 1973u + uint(q.y) * 9277u);
    const vec2 offset = vec2(rand(seed), rand(seed));
    const vec2 u = fract(offset + float(pc.frame & 0xFFFFu) * R2);
    const vec3 dir = cosine_dir(normal, u.x, u.y);
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(world, camera);
    const vec3 origin = world + normal * bias;

    GiReservoir r = gi_res_empty();
    r.origin = world;
    vec3 radiance;
    uint info = 0u;
    RtHit hit;
    if (trace_min(origin, dir, ray_tmin(world), RAY_FAR, false, hit)) {
        const Surface s = surface(origin, dir, hit);
        r.hit = s.position;
        r.normal = packUnorm2x16(gbuffer_encode_normal(s.normal));
        r.albedo = gi_res_pack_albedo(s.albedo);
        if (s.back) {
            info = GI_RES_BACK;
            radiance = vec3(0.0);
        } else {
            radiance = sun_light(s.position, s.normal, s.albedo) + min(s.albedo, vec3(GI_BOUNCE_ALBEDO_MAX)) * gi_cache_read(pc.cache, s.position, s.normal, camera);
        }
    } else {
        r.hit = dir;
        info = GI_RES_SKY;
        radiance = sky_radiance(dir, -pc.light.direction, pc.light.angular_radius, false);
    }
    radiance = clamp_luminance(radiance);
    gi_res_set(r, radiance, info);
    gi_cache_write(pc.cache, world, normal, dir, radiance, camera);

    const float cos_dir = max(dot(dir, normal), 0.0);
    float w_sum = cos_dir > 0.0 ? dot(radiance, GI_RES_LUMA) * PI : 0.0;
    float target = gi_res_target(radiance, dir, normal);
    r.M = 1.0;

    uint pick = hash(index * 9781u ^ hash(pc.frame * 6271u + 17u));
    if ((pc.flags & FLAG_HISTORY) != 0u) {
        const vec2 motion = texelFetch(u_textures[pc.motion_index], p, 0).rg;
        const vec2 prev_uv = (vec2(p) + 0.5) / vec2(pc.full_size) - motion;
        const ivec2 pq = ivec2(floor(prev_uv * vec2(pc.full_size) * 0.25));
        if (all(greaterThanEqual(pq, ivec2(0))) && all(lessThan(pq, pc.quarter_size))) {
            const vec4 prev_guide = texelFetch(u_textures[pc.prev_guide_index], pq, 0);
            GiReservoir pr = pc.prev_reservoirs.data[uint(pq.y * pc.quarter_size.x + pq.x)];
            const uint age = gi_res_info(pr) & GI_RES_AGE_MASK;
            const bool surface_ok = prev_guide.x != GI_DEPTH_SKY && abs(prev_guide.x - linear) <= linear * DEPTH_TOLERANCE && dot(gbuffer_decode_normal(prev_guide.yz), normal) >= NORMAL_TOLERANCE && abs(dot(normal, pr.origin - world)) <= linear * PLANE_TOLERANCE;
            if (surface_ok && pr.M > 0.0 && age < MAX_AGE && !isnan(pr.W) && !isinf(pr.W)) {
                const vec3 pl = reshade(pr);
                const vec3 pd = gi_res_direction(pr, world);
                const float pt = gi_res_target(pl, pd, normal);
                const float pm = min(pr.M, M_CAP);
                const float w = pt * pr.W * pm * gi_res_jacobian(pr, world);
                if (w > 0.0) {
                    w_sum += w;
                    if (rand(pick) * w_sum < w) {
                        r.hit = pr.hit;
                        r.normal = pr.normal;
                        r.albedo = pr.albedo;
                        gi_res_set(r, pl, (gi_res_info(pr) & ~GI_RES_AGE_MASK) | min(age + 1u, GI_RES_AGE_MASK));
                        target = pt;
                    }
                }
                r.M += pm;
            }
        }
    }

    r.W = target > 0.0 ? w_sum / (r.M * target) : 0.0;
    if (isnan(r.W) || isinf(r.W)) r.W = 0.0;
    pc.reservoirs.data[index] = r;
}
