#ifndef RT_SCREEN_REUSE_GLSL
#define RT_SCREEN_REUSE_GLSL

const uint COLOR_NONE = 0xFFFFFFFFu;
const float REUSE_DEPTH = 0.02;
const float REUSE_NORMAL = 0.7;
const float REUSE_EDGE = 0.05;

float screen_reuse(vec3 p_world, vec3 p_normal, out vec3 r_color) {
    r_color = vec3(0.0);
    if (pc.prev_color_index == COLOR_NONE) return 0.0;
    const vec4 clip = pc.camera.curr_view_proj * vec4(p_world, 1.0);
    if (clip.w <= 0.0) return 0.0;
    const vec3 ndc = clip.xyz / clip.w;
    const vec2 uv = ndc.xy * 0.5 + 0.5;
    const float edge = min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y));
    const float fade = smoothstep(0.0, REUSE_EDGE, edge);
    if (fade <= 0.0) return 0.0;
    const ivec2 p = min(ivec2(uv * vec2(pc.full_size)), pc.full_size - 1);
    const float scene = texelFetch(u_textures[pc.depth_index], p, 0).r;
    if (scene == 0.0) return 0.0;
    const float scene_linear = gi_linear_depth(scene, pc.camera.near_z, pc.camera.far_z);
    if (abs(gi_linear_depth(ndc.z, pc.camera.near_z, pc.camera.far_z) - scene_linear) > scene_linear * REUSE_DEPTH) return 0.0;
    if (dot(gbuffer_decode_normal(texelFetch(u_textures[pc.normal_index], p, 0).rg), p_normal) < REUSE_NORMAL) return 0.0;
    const vec2 prev_uv = (vec2(p) + 0.5) / vec2(pc.full_size) - texelFetch(u_textures[pc.motion_index], p, 0).rg;
    if (any(lessThan(prev_uv, vec2(0.0))) || any(greaterThan(prev_uv, vec2(1.0)))) return 0.0;
    r_color = textureLod(sampler2D(u_textures[nonuniformEXT(pc.prev_color_index)], u_samplers[pc.sampler_index]), prev_uv, 0.0).rgb;
    return fade;
}

#endif
