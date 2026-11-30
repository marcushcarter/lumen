#ifndef RT_GI_COMMON_GLSL
#define RT_GI_COMMON_GLSL

const ivec3 GI_CACHE_DIMS = ivec3(48, 24, 48);
const uint GI_CACHE_CELLS = 48u * 24u * 48u;
const uint GI_CACHE_LEVELS = 2u;
const float GI_CACHE_CELL[2] = float[2](1.0, 4.0);
const float GI_CACHE_FIXED = 1024.0;
const float GI_CACHE_SAMPLE_MAX = 32.0;
const uint GI_CACHE_KEY_VALID = 0x80000000u;
const float GI_DEPTH_SKY = 0.0;
const float GI_BOUNCE_ALBEDO_MAX = 0.8;

layout(buffer_reference, scalar) buffer GiCacheFaces { vec4 data[]; };
layout(buffer_reference, scalar) buffer GiCacheKeys { uint data[]; };
layout(buffer_reference, scalar) buffer GiCacheAccum { uvec4 data[]; };

layout(buffer_reference, scalar) readonly buffer GiCache {
    GiCacheFaces faces;
    GiCacheKeys keys;
    GiCacheAccum accum;
    GiCacheKeys accum_keys;
};

bool gi_cache_cell(vec3 p_pos, vec3 p_camera, out uint r_index, out uint r_key) {
    r_index = 0u;
    r_key = 0u;
    for (uint level = 0u; level < GI_CACHE_LEVELS; level++) {
        const float size = GI_CACHE_CELL[level];
        const ivec3 c = ivec3(floor(p_pos / size));
        const ivec3 d = c - ivec3(floor(p_camera / size));
        if (any(lessThan(d, -GI_CACHE_DIMS / 2)) || any(greaterThanEqual(d, GI_CACHE_DIMS / 2))) continue;
        const ivec3 m = ((c % GI_CACHE_DIMS) + GI_CACHE_DIMS) % GI_CACHE_DIMS;
        r_index = level * GI_CACHE_CELLS + uint((m.z * GI_CACHE_DIMS.y + m.y) * GI_CACHE_DIMS.x + m.x);
        r_key = (uint(c.x) & 0x3FFu) | ((uint(c.y) & 0x3FFu) << 10u) | ((uint(c.z) & 0x3FFu) << 20u) | (level << 30u) | GI_CACHE_KEY_VALID;
        return true;
    }
    return false;
}

uvec3 gi_cache_faces(vec3 p_d) {
    return uvec3(p_d.x >= 0.0 ? 0u : 1u, p_d.y >= 0.0 ? 2u : 3u, p_d.z >= 0.0 ? 4u : 5u);
}

uint gi_cache_index(ivec3 p_c, uint p_level, out uint r_key) {
    const ivec3 m = ((p_c % GI_CACHE_DIMS) + GI_CACHE_DIMS) % GI_CACHE_DIMS;
    r_key = (uint(p_c.x) & 0x3FFu) | ((uint(p_c.y) & 0x3FFu) << 10u) | ((uint(p_c.z) & 0x3FFu) << 20u) | (p_level << 30u) | GI_CACHE_KEY_VALID;
    return p_level * GI_CACHE_CELLS + uint((m.z * GI_CACHE_DIMS.y + m.y) * GI_CACHE_DIMS.x + m.x);
}

float gi_cache_sample(GiCache p_cache, vec3 p_pos, vec3 p_n, vec3 p_camera, out vec3 r_radiance) {
    r_radiance = vec3(0.0);
    const vec3 wn = p_n * p_n;
    const uvec3 f = gi_cache_faces(p_n);
    for (uint level = 0u; level < GI_CACHE_LEVELS; level++) {
        const float size = GI_CACHE_CELL[level];
        const vec3 at = p_pos + p_n * (size * 0.5);
        const vec3 g = at / size - 0.5;
        const ivec3 b = ivec3(floor(g));
        const vec3 t = g - vec3(b);
        const ivec3 d = b - ivec3(floor(p_camera / size));
        if (any(lessThan(d, -GI_CACHE_DIMS / 2)) || any(greaterThanEqual(d + 1, GI_CACHE_DIMS / 2))) continue;
        vec3 sum = vec3(0.0);
        float coverage = 0.0;
        float wsum = 0.0;
        for (uint i = 0u; i < 8u; i++) {
            const ivec3 o = ivec3(i & 1u, (i >> 1u) & 1u, i >> 2u);
            const vec3 tw = mix(1.0 - t, t, vec3(o));
            const float w = tw.x * tw.y * tw.z;
            if (w <= 0.0) continue;
            if (dot((vec3(b + o) + 0.5) * size - p_pos, p_n) < 0.0) continue;
            uint key;
            const uint index = gi_cache_index(b + o, level, key);
            if (p_cache.keys.data[index] != key) continue;
            const vec4 fx = p_cache.faces.data[index * 6u + f.x];
            const vec4 fy = p_cache.faces.data[index * 6u + f.y];
            const vec4 fz = p_cache.faces.data[index * 6u + f.z];
            const vec3 cx = vec3(min(fx.a, 1.0), min(fy.a, 1.0), min(fz.a, 1.0));
            const float c = dot(wn, cx);
            if (c <= 0.0) continue;
            sum += w * (wn.x * cx.x * fx.rgb + wn.y * cx.y * fy.rgb + wn.z * cx.z * fz.rgb);
            coverage += w * c;
            wsum += w;
        }
        if (coverage <= 1e-4) return 0.0;
        r_radiance = sum / coverage;
        return coverage / max(wsum, 1e-4) * min(wsum * 2.0, 1.0);
    }
    return 0.0;
}

bool gi_cache_lookup(GiCache p_cache, vec3 p_pos, vec3 p_n, vec3 p_camera, out vec3 r_radiance) {
    return gi_cache_sample(p_cache, p_pos, p_n, p_camera, r_radiance) >= 0.5;
}

vec3 gi_cache_read(GiCache p_cache, vec3 p_pos, vec3 p_n, vec3 p_camera) {
    vec3 r;
    gi_cache_sample(p_cache, p_pos, p_n, p_camera, r);
    return r;
}

void gi_cache_write(GiCache p_cache, vec3 p_pos, vec3 p_n, vec3 p_dir, vec3 p_radiance, vec3 p_camera) {
    uint index, key;
    if (!gi_cache_cell(p_pos + p_n * (GI_CACHE_CELL[0] * 0.5), p_camera, index, key)) return;
    p_cache.accum_keys.data[index] = key;
    const vec3 l = min(p_radiance, vec3(GI_CACHE_SAMPLE_MAX));
    const vec3 w = p_dir * p_dir;
    const uvec3 f = gi_cache_faces(p_dir);
    for (uint a = 0u; a < 3u; a++) {
        if (w[a] <= 0.0) continue;
        const uvec3 v = uvec3(l * w[a] * GI_CACHE_FIXED);
        const uint slot = index * 6u + f[a];
        atomicAdd(p_cache.accum.data[slot].x, v.x);
        atomicAdd(p_cache.accum.data[slot].y, v.y);
        atomicAdd(p_cache.accum.data[slot].z, v.z);
        atomicAdd(p_cache.accum.data[slot].w, uint(w[a] * GI_CACHE_FIXED));
    }
}

ivec2 gi_guide_pixel(ivec2 p_q, float p_w, ivec2 p_full) {
    const uint cell = uint(p_w + 0.5) & 15u;
    return min(p_q * 4 + ivec2(cell & 3u, cell >> 2u), p_full - 1);
}

vec3 gi_world_position(mat4 p_inv_view_proj, vec3 p_camera, ivec2 p_pixel, float p_linear, ivec2 p_full) {
    const vec2 ndc = (vec2(p_pixel) + 0.5) * (2.0 / vec2(p_full)) - 1.0;
    const vec4 h = p_inv_view_proj * vec4(ndc, 0.5, 1.0);
    const vec4 c = p_inv_view_proj * vec4(0.0, 0.0, 0.5, 1.0);
    const vec3 dir = normalize(h.xyz / h.w - p_camera);
    const vec3 forward = normalize(c.xyz / c.w - p_camera);
    return p_camera + dir * (p_linear / max(dot(dir, forward), 1e-4));
}

float gi_plane_weight(vec3 p_center, vec3 p_normal, vec3 p_tap, float p_linear, float p_tolerance) {
    const float d = abs(dot(p_normal, p_tap - p_center));
    return max(1.0 - d / (p_linear * p_tolerance), 0.0);
}

float gi_linear_depth(float p_raw, float p_near, float p_far) {
    return p_raw == 0.0 ? GI_DEPTH_SKY : p_near * p_far / (p_raw * (p_far - p_near) + p_near);
}

#endif
