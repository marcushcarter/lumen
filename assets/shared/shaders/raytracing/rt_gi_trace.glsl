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
#include "raytracing/rt_gi_surfel_types.glsl"
#include "lighting/sun_receiver_common.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(set = 0, binding = 0) uniform texture2D u_textures[];
layout(set = 0, binding = 2) uniform sampler u_samplers[];
layout(set = 0, binding = 2) uniform samplerShadow u_shadow_samplers[];
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D u_storage_rgba16f[];

layout(push_constant, scalar) uniform Push {
    RtSceneBuffer scene;
    CameraBuffer camera;
    DirectLightBuffer light;
    GeometryBuffer geometry;
    TerrainBuffer terrain;
    SunReceiverBuffer receivers;
    SurfelCacheBuffer surfel_cache;
    uint cascade_index[2];
    uint shadow_sampler_index;
    uint depth_index;
    uint normal_index;
    uint guide_slot;
    uint sample_slot;
    uint prev_guide_index;
    uint prev_slow_index;
    uint motion_index;
    uint sampler_index;
    uint fallback_slot;
    uint frame;
    uint flags;
    ivec2 full_size;
    uint prev_color_index;
    uint player_shadow_index;
} pc;

#include "raytracing/rt_trace.glsl"
#include "raytracing/rt_gi_sun.glsl"
#include "raytracing/rt_gi_surfel.glsl"
#include "raytracing/rt_screen_reuse.glsl"

const float ON_SCREEN_DEPTH = 0.05;

bool surfel_cacheable(uint p_instance) {
    return p_instance == RT_TERRAIN_HIT || (pc.scene.instances.data[p_instance].flags & RT_INSTANCE_SKINNED) == 0u;
}

bool on_screen(vec3 p_world) {
    const vec4 clip = pc.camera.curr_view_proj * vec4(p_world, 1.0);
    if (clip.w <= 0.0) return false;
    const vec3 ndc = clip.xyz / clip.w;
    if (any(greaterThan(abs(ndc.xy), vec2(1.0)))) return false;
    const ivec2 p = min(ivec2((ndc.xy * 0.5 + 0.5) * vec2(pc.full_size)), pc.full_size - 1);
    const float scene = texelFetch(u_textures[pc.depth_index], p, 0).r;
    if (scene == 0.0) return false;
    const float scene_linear = gi_linear_depth(scene, pc.camera.near_z, pc.camera.far_z);
    return gi_linear_depth(ndc.z, pc.camera.near_z, pc.camera.far_z) <= scene_linear * (1.0 + ON_SCREEN_DEPTH);
}

const uint GUIDE_ORDER[16] = uint[16](5u, 10u, 6u, 9u, 1u, 4u, 2u, 7u, 8u, 13u, 11u, 14u, 0u, 3u, 12u, 15u);
const uint TRACE_ORDER[16] = uint[16](0u, 10u, 2u, 8u, 5u, 15u, 7u, 13u, 1u, 11u, 3u, 9u, 4u, 14u, 6u, 12u);
const vec2 R2 = vec2(0.7548776662, 0.5698402910);
const uint FLAG_HISTORY = 1u << 0u;
const float SAME_NORMAL = 0.9;
const float SELF_HIT_SCALE = 3.0;
const uint SEQUENCE_STRIDE = 4u;
const uint NEW_SAMPLES = 2u;
const uint YOUNG_SAMPLES = 1u;
const float NEW_FRAMES = 1.0;
const float YOUNG_FRAMES = 8.0;

vec3 shade_bounce(Surface p_s, uint p_instance, inout uint r_seed, inout float r_fallbacks) {
    const vec3 to_sun = -pc.light.direction;
    const vec3 camera = pc.camera.position.xyz;
    vec3 radiance = sun_light_gi(p_s.position, p_s.normal, p_s.albedo);
    vec3 cached;
    if (surfel_lookup(p_s.position, p_s.normal, surfel_cacheable(p_instance) && !on_screen(p_s.position), cached)) return radiance + p_s.albedo * cached;
    r_fallbacks += 1.0;
    const vec3 dir2 = cosine_dir(p_s.normal, rand(r_seed), rand(r_seed));
    const float bias2 = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_s.position, camera);
    const vec3 origin2 = p_s.position + p_s.normal * bias2;
    RtHit hit2;
    if (!trace_min(origin2, dir2, ray_tmin(p_s.position), RAY_FAR, false, hit2)) {
        radiance += p_s.albedo * sky_radiance(dir2, to_sun, pc.light.angular_radius, false);
    } else {
        const Surface s2 = surface(origin2, dir2, hit2);
        if (!s2.back) radiance += p_s.albedo * sun_light_gi(s2.position, s2.normal, s2.albedo);
    }
    return radiance;
}

vec3 bounce(vec3 p_position, vec3 p_normal, vec3 p_dir, inout uint r_seed, inout float r_fallbacks) {
    const vec3 to_sun = -pc.light.direction;
    const vec3 camera = pc.camera.position.xyz;
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, camera);
    const vec3 origin = p_position + p_normal * bias;
    const float tmin = ray_tmin(p_position);
    RtHit hit;
    if (!trace_min(origin, p_dir, tmin, RAY_FAR, false, hit)) return sky_radiance(p_dir, to_sun, pc.light.angular_radius, false);
    Surface s = surface(origin, p_dir, hit);
    if (s.back && hit.t < tmin * SELF_HIT_SCALE) {
        const vec3 retry = s.position + p_dir * tmin;
        if (!trace_min(retry, p_dir, 0.0, RAY_FAR, false, hit)) return sky_radiance(p_dir, to_sun, pc.light.angular_radius, false);
        s = surface(retry, p_dir, hit);
    }
    if (s.back) return vec3(0.0);
    vec3 prev;
    const float reuse = screen_reuse(s.position, s.normal, prev);
    if (reuse >= 1.0) return prev;
    return mix(shade_bounce(s, hit.instance, r_seed, r_fallbacks), prev, reuse);
}

void main() {
    const ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 quarter_size = min(imageSize(u_storage_rgba16f[pc.guide_slot]), imageSize(u_storage_rgba16f[pc.sample_slot]));
    if (any(greaterThanEqual(q, quarter_size))) return;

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
    if (dg == 0.0) {
        imageStore(u_storage_rgba16f[pc.sample_slot], q, vec4(0.0));
        imageStore(u_storage_rgba16f[pc.fallback_slot], q, vec4(0.0, 0.0, 0.0, 1.0));
        return;
    }

    const uint block_hash = hash(uint(q.x) * 73856093u ^ uint(q.y) * 19349663u);
    const uint cell = TRACE_ORDER[(pc.frame + block_hash) & 15u];
    ivec2 p = min(q * 4 + ivec2(cell & 3u, cell >> 2u), pc.full_size - 1);
    float depth = texelFetch(u_textures[pc.depth_index], p, 0).r;
    const vec3 guide_normal = gbuffer_decode_normal(ng);
    const float guide_linear = gi_linear_depth(dg, pc.camera.near_z, pc.camera.far_z);
    if (depth == 0.0 || abs(gi_linear_depth(depth, pc.camera.near_z, pc.camera.far_z) - guide_linear) > guide_linear * GI_SAME_DEPTH || dot(gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg), guide_normal) < SAME_NORMAL) {
        p = pg;
        depth = dg;
    }

    const vec2 ndc = (vec2(p) + 0.5) * (2.0 / vec2(pc.full_size)) - 1.0;
    const vec4 h = pc.camera.inv_view_proj * vec4(ndc, depth, 1.0);
    const vec3 world = h.xyz / h.w;
    const vec3 normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);

    float history = 0.0;
    if ((pc.flags & FLAG_HISTORY) != 0u) {
        const vec2 motion = texelFetch(u_textures[pc.motion_index], pg, 0).rg;
        const vec2 prev_uv = (vec2(pg) + 0.5) / vec2(pc.full_size) - motion;
        const ivec2 pq = ivec2(floor(prev_uv * vec2(pc.full_size) * 0.25));
        if (all(greaterThanEqual(pq, ivec2(0))) && all(lessThan(pq, quarter_size))) {
            const vec4 prev_guide = texelFetch(u_textures[pc.prev_guide_index], pq, 0);
            if (prev_guide.x != GI_DEPTH_SKY && abs(prev_guide.x - guide_linear) <= guide_linear * GI_SAME_DEPTH && dot(gbuffer_decode_normal(prev_guide.yz), guide_normal) >= GI_SAME_NORMAL) history = texelFetch(u_textures[pc.prev_slow_index], pq, 0).a;
        }
    }
    const uint samples = history < NEW_FRAMES ? NEW_SAMPLES : (history < YOUNG_FRAMES ? YOUNG_SAMPLES : 1u);

    uint seed = hash(block_hash ^ (pc.frame * 26699u + 1u));
    const vec2 offset = vec2(float(block_hash & 0xFFFFu), float(block_hash >> 16u)) * (1.0 / 65536.0);
    vec3 sum = vec3(0.0);
    float fallbacks = 0.0;
    for (uint k = 0u; k < samples; k++) {
        const vec2 u = fract(offset + float((pc.frame * SEQUENCE_STRIDE + k) & 0xFFFFu) * R2);
        sum += gi_clamp_luminance(bounce(world, normal, cosine_dir(normal, u.x, u.y), seed, fallbacks));
    }
    imageStore(u_storage_rgba16f[pc.sample_slot], q, vec4(sum / float(samples), float(samples)));
    imageStore(u_storage_rgba16f[pc.fallback_slot], q, vec4(fallbacks / float(samples), 0.0, 0.0, 1.0));
}
