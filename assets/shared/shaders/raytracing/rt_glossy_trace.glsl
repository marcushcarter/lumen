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
#include "common/brdf.glsl"
#include "common/terrain.glsl"
#include "raytracing/rt_common.glsl"
#include "raytracing/rt_gi_common.glsl"
#include "raytracing/rt_reflect_common.glsl"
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
    uint sampler_index;
    uint depth_index;
    uint normal_index;
    uint surface_index;
    uint albedo_index;
    uint guide_index;
    uint sample_slot;
    uint frame;
    uint player_shadow_index;
    ivec2 full_size;
} pc;

#include "raytracing/rt_trace.glsl"
#include "raytracing/rt_gi_sun.glsl"
#define SURFEL_READ_ONLY
#include "raytracing/rt_gi_surfel.glsl"

const float SELF_HIT_SCALE = 3.0;
const float LUMINANCE_MAX = 16.0;
const float QUARTER_SCALE = 4.0;

vec3 clamp_luminance(vec3 p_radiance) {
    if (any(isnan(p_radiance)) || any(isinf(p_radiance))) return vec3(0.0);
    const vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, GI_LUMA);
    return l > LUMINANCE_MAX ? r * (LUMINANCE_MAX / l) : r;
}

vec3 glossy(vec3 p_position, vec3 p_normal, vec3 p_dir) {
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
    if (s.back) return vec3(0.0);
    const vec3 v = -p_dir;
    const vec3 f0 = brdf_f0(s.base, s.metallic);
    const vec3 sun_spec = brdf_specular(s.normal, v, to_sun, f0, brdf_alpha(s.roughness, pc.light.angular_radius)) * PI;
    const vec3 radiance = sun_light_gi(s.position, s.normal, s.albedo + sun_spec);
    vec3 incoming;
    if (!surfel_irradiance(s.position, s.normal, incoming)) incoming = sky_ambient(s.normal);
    return radiance + (s.albedo + brdf_env(f0, s.roughness, max(dot(s.normal, v), 1e-4))) * incoming;
}

void main() {
    const ivec2 q = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 quarter_size = min(textureSize(u_textures[pc.guide_index], 0), imageSize(u_storage_rgba16f[pc.sample_slot]));
    if (any(greaterThanEqual(q, quarter_size))) return;
    const vec4 guide = texelFetch(u_textures[pc.guide_index], q, 0);
    if (guide.x == GI_DEPTH_SKY) {
        imageStore(u_storage_rgba16f[pc.sample_slot], q, vec4(0.0, 0.0, 0.0, RF_NONE));
        return;
    }
    const ivec2 p = gi_guide_pixel(q, guide.w, pc.full_size);
    const vec2 surface_rm = texelFetch(u_textures[pc.surface_index], p, 0).rg;
    const float depth = texelFetch(u_textures[pc.depth_index], p, 0).r;
    const vec2 ndc = (vec2(p) + 0.5) * (2.0 / vec2(pc.full_size)) - 1.0;
    const vec4 wh = pc.camera.inv_view_proj * vec4(ndc, depth, 1.0);
    const vec3 world = wh.xyz / wh.w;
    const vec3 normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);
    const vec3 v = normalize(pc.camera.position.xyz - world);
    const vec3 f0 = brdf_f0(srgb_to_linear(texelFetch(u_textures[pc.albedo_index], p, 0).rgb), surface_rm.y);
    const float strength = dot(brdf_env(f0, surface_rm.x, max(dot(normal, v), 1e-4)), GI_LUMA);
    if (glossy_weight(surface_rm.x) <= 0.0 || (surface_rm.y <= 0.0 && strength < GL_STRONG)) {
        imageStore(u_storage_rgba16f[pc.sample_slot], q, vec4(0.0, 0.0, 0.0, RF_NONE));
        return;
    }

    const float alpha = brdf_alpha(max(surface_rm.x, GL_ROUGH_MIN), 0.0);
    const float pixel_angle = QUARTER_SCALE * 2.0 * pc.camera.tan_half_fov_y / float(pc.full_size.y);
    g_cone_width = pixel_angle * distance(pc.camera.position.xyz, world);
    g_cone_spread = pixel_angle + alpha;
    const vec2 u = gi_noise(q, pc.frame, 5u);
    vec3 dir = reflect(-v, brdf_sample_vndf(normal, v, alpha, u.x, u.y));
    if (dot(dir, normal) <= 0.0) dir = reflect(-v, normal);
    imageStore(u_storage_rgba16f[pc.sample_slot], q, vec4(clamp_luminance(glossy(world, normal, dir)), 1.0));
}
