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
#include "common/terrain.glsl"
#include "raytracing/rt_common.glsl"
#include "common/brdf.glsl"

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
    TerrainBuffer terrain;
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
    uint surface_index;
} pc;

const uint FLAG_RESET = 1u << 0u;
const uint BOUNCES = 2u;
const float HISTORY_MAX = 64.0;
const float RADIANCE_MAX = 64.0;

#include "raytracing/rt_trace.glsl"

const float SPECULAR_PROB_MIN = 0.1;
const float SPECULAR_PROB_MAX = 0.9;

struct Vertex {
    vec3 position;
    vec3 normal;
    vec3 base;
    float roughness;
    float metallic;
};

vec3 shade_sun(Vertex p_x, vec3 p_v) {
    const vec3 l = -pc.light.direction;
    const float n_dot_l = dot(p_x.normal, l);
    if (n_dot_l <= 0.0) return vec3(0.0);
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_x.position, pc.camera.position.xyz);
    RtHit hit;
    if (trace_min(p_x.position + p_x.normal * bias, l, ray_tmin(p_x.position), RAY_FAR, true, hit)) return vec3(0.0);
    const vec3 diffuse = p_x.base * (1.0 - p_x.metallic);
    const vec3 f0 = brdf_f0(p_x.base, p_x.metallic);
    const vec3 spec = brdf_specular(p_x.normal, p_v, l, f0, brdf_alpha(p_x.roughness, pc.light.angular_radius));
    return (diffuse / PI + spec) * pc.light.illuminance * n_dot_l;
}

bool sample_lobe(Vertex p_x, vec3 p_v, inout uint r_seed, out vec3 r_dir, out vec3 r_weight) {
    const vec3 diffuse = p_x.base * (1.0 - p_x.metallic);
    const vec3 f0 = brdf_f0(p_x.base, p_x.metallic);
    const float n_dot_v = max(dot(p_x.normal, p_v), 1e-4);
    const float spec_w = dot(brdf_fresnel(f0, n_dot_v), BRDF_LUMA);
    const float diff_w = dot(diffuse, BRDF_LUMA);
    float p_spec = spec_w / max(spec_w + diff_w, 1e-6);
    if (diff_w > 0.0 && spec_w > 0.0) p_spec = clamp(p_spec, SPECULAR_PROB_MIN, SPECULAR_PROB_MAX);
    if (rand(r_seed) < p_spec) {
        const float alpha = brdf_alpha(p_x.roughness, 0.0);
        const vec3 h = brdf_sample_half(p_x.normal, alpha, rand(r_seed), rand(r_seed));
        r_dir = reflect(-p_v, h);
        const float n_dot_l = dot(p_x.normal, r_dir);
        if (n_dot_l <= 0.0) return false;
        const float n_dot_h = max(dot(p_x.normal, h), 1e-4);
        const float v_dot_h = max(dot(p_v, h), 0.0);
        const float g = brdf_g1(n_dot_v, alpha) * brdf_g1(n_dot_l, alpha);
        r_weight = brdf_fresnel(f0, v_dot_h) * g * v_dot_h / (n_dot_h * n_dot_v) / p_spec;
        return true;
    }
    r_dir = cosine_dir(p_x.normal, rand(r_seed), rand(r_seed));
    r_weight = diffuse / (1.0 - p_spec);
    return true;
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
        Vertex x;
        x.position = h.xyz / h.w;
        x.normal = gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg);
        x.base = srgb_to_linear(texelFetch(u_textures[pc.albedo_index], p, 0).rgb);
        const vec2 surf = pc.surface_index != 0xFFFFFFFFu ? texelFetch(u_textures[pc.surface_index], p, 0).rg : vec2(0.5, 0.0);
        x.roughness = surf.x;
        x.metallic = surf.y;
        vec3 v = normalize(pc.camera.position.xyz - x.position);
        uint seed = hash(uint(p.x) * 1973u + uint(p.y) * 9277u + pc.frame * 26699u);

        color = shade_sun(x, v);
        vec3 throughput = vec3(1.0);
        for (uint bounce = 0u; bounce < BOUNCES; bounce++) {
            vec3 dir;
            vec3 weight;
            if (!sample_lobe(x, v, seed, dir, weight)) break;
            throughput *= weight;
            if (dot(throughput, BRDF_LUMA) <= 0.0) break;
            const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(x.position, pc.camera.position.xyz);
            const vec3 origin = x.position + x.normal * bias;
            RtHit hit;
            if (!trace_min(origin, dir, ray_tmin(x.position), RAY_FAR, false, hit)) {
                color += min(throughput * sky_radiance(dir, to_sun, pc.light.angular_radius, false), vec3(RADIANCE_MAX));
                break;
            }
            const Surface s = surface(origin, dir, hit);
            if (s.back) break;
            x.position = s.position;
            x.normal = s.normal;
            x.base = s.base;
            x.roughness = s.roughness;
            x.metallic = s.metallic;
            v = -dir;
            color += min(throughput * shade_sun(x, v), vec3(RADIANCE_MAX));
        }
    }

    vec4 history = (pc.flags & FLAG_RESET) != 0u ? vec4(0.0) : imageLoad(u_storage_rgba32f[pc.history_slot], p);
    const float count = min(history.a + 1.0, HISTORY_MAX);
    const vec3 accum = mix(history.rgb, color, 1.0 / count);
    imageStore(u_storage_rgba32f[pc.history_slot], p, vec4(accum, count));
    imageStore(u_storage_rgba16f[pc.out_slot], p, display_output(accum * pc.camera.pre_exposure, p));
}
