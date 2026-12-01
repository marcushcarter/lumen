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

#define RF_TILES
#include "common/geometry.glsl"
#include "common/camera.glsl"
#include "common/direct_light.glsl"
#include "common/gbuffer.glsl"
#include "common/color.glsl"
#include "common/sky.glsl"
#include "common/brdf.glsl"
#include "common/terrain.glsl"
#include "raytracing/rt_common.glsl"
#include "raytracing/rt_gi_common.glsl"
#include "raytracing/rt_reflect_common.glsl"
#include "raytracing/rt_gi_surfel_types.glsl"
#include "lighting/sun_receiver_common.glsl"

layout(local_size_x = 64) in;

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
    RfRayBuffer rays;
    uint cascade_index[2];
    uint shadow_sampler_index;
    uint sampler_index;
    uint depth_index;
    uint normal_index;
    uint guide_index;
    uint sample_slot;
    uint motion_index;
    uint prev_color_index;
    uint frame;
    ivec2 full_size;
    uint player_shadow_index;
} pc;

#include "raytracing/rt_trace.glsl"
#include "raytracing/rt_gi_sun.glsl"
#include "raytracing/rt_gi_surfel.glsl"
#include "raytracing/rt_screen_reuse.glsl"

const float ON_SCREEN_DEPTH = 0.05;
const float SELF_HIT_SCALE = 3.0;
const float LUMINANCE_MAX = 32.0;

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

vec3 clamp_luminance(vec3 p_radiance) {
    if (any(isnan(p_radiance)) || any(isinf(p_radiance))) return vec3(0.0);
    const vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, GI_LUMA);
    return l > LUMINANCE_MAX ? r * (LUMINANCE_MAX / l) : r;
}

vec3 shade_hit(Surface p_s, vec3 p_dir, uint p_instance) {
    const vec3 to_sun = -pc.light.direction;
    const vec3 v = -p_dir;
    const vec3 f0 = brdf_f0(p_s.base, p_s.metallic);
    const vec3 sun_spec = brdf_specular(p_s.normal, v, to_sun, f0, brdf_alpha(p_s.roughness, pc.light.angular_radius)) * PI;
    const vec3 radiance = sun_light_gi(p_s.position, p_s.normal, p_s.albedo + sun_spec);
    vec3 incoming;
    if (!surfel_lookup(p_s.position, p_s.normal, surfel_cacheable(p_instance) && !on_screen(p_s.position), incoming)) incoming = sky_ambient(p_s.normal);
    return radiance + (p_s.albedo + brdf_env(f0, p_s.roughness, max(dot(p_s.normal, v), 1e-4))) * incoming;
}

vec3 reflection(vec3 p_position, vec3 p_normal, vec3 p_dir, out float r_t) {
    r_t = RAY_FAR;
    const vec3 to_sun = -pc.light.direction;
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, pc.camera.position.xyz);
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
    r_t = distance(origin, s.position);
    if (s.back) return vec3(0.0);
    vec3 prev;
    const float reuse = screen_reuse(s.position, s.normal, prev);
    if (reuse >= 1.0) return prev;
    return mix(shade_hit(s, p_dir, hit.instance), prev, reuse);
}

void main() {
    const uint i = gl_GlobalInvocationID.x;
    if (i >= pc.rays.args.w) return;
    const ivec2 h = rf_unpack(pc.rays.rays[i * pc.rays.stride + pc.rays.phase]);
    const vec4 guide = texelFetch(u_textures[pc.guide_index], h, 0);
    const ivec2 p = rf_guide_pixel(h, guide.w, pc.full_size);

    const float depth = texelFetch(u_textures[pc.depth_index], p, 0).r;
    const vec2 ndc = (vec2(p) + 0.5) * (2.0 / vec2(pc.full_size)) - 1.0;
    const vec4 wh = pc.camera.inv_view_proj * vec4(ndc, depth, 1.0);
    const vec3 world = wh.xyz / wh.w;
    const vec3 normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);
    const vec3 v = normalize(pc.camera.position.xyz - world);
    const float alpha = brdf_alpha(rf_guide_roughness(guide.w), 0.0);
    const float pixel_angle = 2.0 * pc.camera.tan_half_fov_y / float(pc.full_size.y);
    g_cone_width = pixel_angle * distance(pc.camera.position.xyz, world);
    g_cone_spread = pixel_angle + alpha;

    uint seed = hash(hash(uint(h.x) * 73856093u ^ uint(h.y) * 19349663u) ^ (pc.frame * 26699u + 1u));
    vec3 dir = reflect(-v, brdf_sample_half(normal, alpha, rand(seed), rand(seed)));
    if (dot(dir, normal) <= 0.0) dir = reflect(-v, normal);
    float t;
    const vec3 radiance = clamp_luminance(reflection(world, normal, dir, t));
    imageStore(u_storage_rgba16f[pc.sample_slot], h, vec4(radiance, t));
}
