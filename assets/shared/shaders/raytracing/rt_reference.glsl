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
} pc;

const uint FLAG_RESET = 1u << 0u;
const uint BOUNCES = 2u;
const float HISTORY_MAX = 64.0;
const float RADIANCE_MAX = 64.0;

#include "raytracing/rt_trace.glsl"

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
            if (!trace_min(origin, dir, ray_tmin(position), RAY_FAR, false, hit)) {
                color += throughput * sky_radiance(dir, to_sun, pc.light.angular_radius, false);
                break;
            }
            const Surface s = surface(origin, dir, hit);
            if (s.back) break;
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
