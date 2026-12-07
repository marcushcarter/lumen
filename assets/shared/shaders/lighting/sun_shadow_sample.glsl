#ifndef SUN_SHADOW_SAMPLE_GLSL
#define SUN_SHADOW_SAMPLE_GLSL

#ifndef SHADOW_CASCADE_SLOTS
#define SHADOW_CASCADE_SLOTS 3u
#endif
const uint CASCADE_COUNT = SHADOW_CASCADE_SLOTS;
const float CASCADE_MARGIN = 0.01;
const float CASCADE_BLEND = 0.1;
const float WIDE_BIAS_SCALE = 1.5;

const uint HEIGHTFIELD_LEVELS = 2u;
const float HEIGHTFIELD_PENUMBRA_MIN = 0.2;
const float HEIGHTFIELD_PENUMBRA_SCALE = 0.01;
const float HEIGHTFIELD_FADE_START = 0.9;
const float HEIGHTFIELD_FADE_END = 0.98;

const uint SHADOW_MAP_NONE = 0xFFFFFFFFu;




bool player_shadow_covers(ivec2 p_pixel) {
    const uvec4 r = pc.direct_light.player_shadow_rect;
    return pc.player_shadow_index != SHADOW_MAP_NONE && uint(p_pixel.x) >= r.x && uint(p_pixel.y) >= r.y && uint(p_pixel.x) < r.z && uint(p_pixel.y) < r.w;
}

float player_shadow(vec2 p_ndc, float p_depth, vec3 p_n) {
    const vec4 params = pc.direct_light.player_shadow_params;
    const vec4 h = pc.direct_light.player_shadow_screen * vec4(p_ndc, p_depth, 1.0);
    const vec3 s = h.xyz / h.w + mat3(pc.direct_light.player_shadow_view_proj) * (p_n * params.x);
    const vec2 uv = s.xy * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0))) || s.z <= 0.0 || s.z >= 1.0) return 1.0;
    const float ref = s.z - params.y;
    const vec2 texel = 0.5 / vec2(textureSize(u_textures[nonuniformEXT(pc.player_shadow_index)], 0));
    float lit = 0.0;
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(pc.player_shadow_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv + vec2(-texel.x, -texel.y), ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(pc.player_shadow_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv + vec2(texel.x, -texel.y), ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(pc.player_shadow_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv + vec2(-texel.x, texel.y), ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(pc.player_shadow_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv + vec2(texel.x, texel.y), ref));
    return lit * 0.25;
}

float shadow_pcf(uint p_index, vec2 p_uv, float p_ref) {
    const vec2 texel = 0.5 / vec2(textureSize(u_textures[nonuniformEXT(p_index)], 0));
    float lit = 0.0;
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(p_uv + vec2(-texel.x, -texel.y), p_ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(p_uv + vec2(texel.x, -texel.y), p_ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(p_uv + vec2(-texel.x, texel.y), p_ref));
    lit += texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(p_uv + vec2(texel.x, texel.y), p_ref));
    return lit * 0.25;
}

float shadow_pcf_wide(uint p_index, vec2 p_uv, float p_ref) {
    const vec2 texel = 1.0 / vec2(textureSize(u_textures[nonuniformEXT(p_index)], 0));
    const float weights[3] = float[3](1.0, 2.0, 1.0);
    float lit = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            const vec2 uv = p_uv + vec2(float(x), float(y)) * texel;
            lit += weights[x + 1] * weights[y + 1] * texture(sampler2DShadow(u_textures[nonuniformEXT(p_index)], u_shadow_samplers[nonuniformEXT(pc.shadow_sampler_index)]), vec3(uv, p_ref));
        }
    }
    return lit * (1.0 / 16.0);
}

bool cascade_shadow(uint p_cascade, vec3 p_world, vec3 p_n, out float r_lit, out float r_edge) {
    r_lit = 1.0;
    r_edge = 1.0;
    const uint index = pc.cascade_index[p_cascade];
    const vec4 params = pc.direct_light.cascade_params[p_cascade];
    if (index == SHADOW_MAP_NONE || params.z == 0.0) return false;
    const vec3 s = (pc.direct_light.cascade_view_proj[p_cascade] * vec4(p_world + p_n * params.x, 1.0)).xyz;
    r_edge = max(max(abs(s.x), abs(s.y)), s.z);
    if (r_edge >= 1.0 - CASCADE_MARGIN || s.z >= 1.0) return false;
    r_lit = p_cascade == 0u ? shadow_pcf(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - params.y) : shadow_pcf_wide(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - params.y * WIDE_BIAS_SCALE);
    return true;
}

float sun_shadow(vec3 p_world, vec3 p_n) {
    for (uint c = 0u; c < CASCADE_COUNT; c++) {
        float lit;
        float edge;
        if (!cascade_shadow(c, p_world, p_n, lit, edge)) continue;
        const float fade = smoothstep(1.0 - CASCADE_BLEND, 1.0 - CASCADE_MARGIN, edge);
        if (fade <= 0.0) return lit;
        float next = 1.0;
        for (uint n = c + 1u; n < CASCADE_COUNT; n++) {
            float next_edge;
            if (cascade_shadow(n, p_world, p_n, next, next_edge)) break;
        }
        return mix(lit, next, fade);
    }
    return 1.0;
}

float heightfield_lit(uint p_value, float p_texel, float p_y, float p_bias) {
    const vec4 params = pc.heightfield.params;
    const float shadow_height = params.x + float(p_value & 0xFFFFu) * (1.0 / 65535.0) * params.y;
    const float distance = float(p_value >> 16u) * p_texel;
    const float penumbra = HEIGHTFIELD_PENUMBRA_MIN + distance * HEIGHTFIELD_PENUMBRA_SCALE;
    return smoothstep(-penumbra, penumbra, p_y + p_bias - shadow_height);
}

float heightfield_map(uint p_map, vec3 p_world, vec3 p_n) {
    const vec4 area = pc.heightfield.area[p_map];
    if (area.w == 0.0) return 1.0;
    const vec4 axis = pc.heightfield.axis[p_map];
    const float texel = area.z;
    const vec3 w = p_world + p_n * axis.w;
    const vec2 rel = w.xz - area.xy;
    const vec2 side = vec2(-axis.y, axis.x);
    const uint size = uint(textureSize(usampler2D(u_utextures[nonuniformEXT(pc.heightfield.textures[p_map])], u_samplers[nonuniformEXT(pc.point_sampler_index)]), 0).x);
    const float half_extent = 0.5 * float(size) * texel;
    const vec2 g = vec2(dot(rel, side) + half_extent, half_extent - dot(rel, axis.xy)) / texel - 0.5;
    const float last = float(size - 1u);
    if (any(lessThan(g, vec2(0.0))) || any(greaterThanEqual(g, vec2(last)))) return 1.0;
    const vec2 i = floor(g);
    const vec2 f = g - i;
    const uvec4 v = textureGather(usampler2D(u_utextures[nonuniformEXT(pc.heightfield.textures[p_map])], u_samplers[nonuniformEXT(pc.point_sampler_index)]), (i + 1.0) / float(size));
    const float l00 = heightfield_lit(v.w, texel, w.y, axis.z);
    const float l10 = heightfield_lit(v.z, texel, w.y, axis.z);
    const float l01 = heightfield_lit(v.x, texel, w.y, axis.z);
    const float l11 = heightfield_lit(v.y, texel, w.y, axis.z);
    const float lit = mix(mix(l00, l10, f.x), mix(l01, l11, f.x), f.y);
    const vec2 e = abs(g / last * 2.0 - 1.0);
    return mix(lit, 1.0, smoothstep(HEIGHTFIELD_FADE_START, HEIGHTFIELD_FADE_END, max(e.x, e.y)));
}

float heightfield_level(uint p_level, vec3 p_world, vec3 p_n) {
    const float lit = heightfield_map(2u * p_level, p_world, p_n);
    const float old_weight = pc.heightfield.blend[p_level];
    if (old_weight <= 0.0) return lit;
    return mix(lit, heightfield_map(2u * p_level + 1u, p_world, p_n), old_weight);
}

float heightfield_shadow(vec3 p_world, vec3 p_n) {
    if (all(equal(uvec2(pc.heightfield), uvec2(0u)))) return 1.0;
    const vec4 fade = pc.heightfield.fade;
    const float d = distance(p_world.xz, pc.camera.position.xz);
    const float far_weight = 1.0 - smoothstep(fade.z, fade.w, d);
    if (far_weight <= 0.0) return 1.0;
    const float far_lit = mix(1.0, heightfield_level(1u, p_world, p_n), far_weight);
    const float near_weight = 1.0 - smoothstep(fade.x, fade.y, d);
    if (near_weight <= 0.0 || far_lit <= 0.0) return far_lit;
    return mix(far_lit, min(far_lit, heightfield_level(0u, p_world, p_n)), near_weight);
}

#endif
