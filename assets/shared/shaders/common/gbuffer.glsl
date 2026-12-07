#ifndef GBUFFER_GLSL
#define GBUFFER_GLSL

vec2 _oct_wrap(vec2 v) {
    return (1.0 - abs(v.yx)) * vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0);
}

vec2 gbuffer_encode_normal(vec3 n) {
    n /= abs(n.x) + abs(n.y) + abs(n.z);
    vec2 e = n.z >= 0.0 ? n.xy : _oct_wrap(n.xy);
    return e * 0.5 + 0.5;
}

vec3 gbuffer_decode_normal(vec2 e) {
    vec2 f = e * 2.0 - 1.0;
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    float t = clamp(-n.z, 0.0, 1.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

const uint GB_MODEL_UNLIT = 1u;
const uint GB_FLAG_EMISSIVE = 2u;
const uint GB_FLAG_SKINNED = 4u;

float gbuffer_pack_bits(uint p_bits) { return float(p_bits) * (1.0 / 255.0); }
uint gbuffer_unpack_bits(float p_v) { return uint(p_v * 255.0 + 0.5); }

uint gbuffer_pack_rgb9e5(vec3 c) {
    c = clamp(c, vec3(0.0), vec3(65408.0));
    const float m = max(c.r, max(c.g, c.b));
    int e = int(max(-16.0, floor(log2(max(m, 1e-30))))) + 16;
    float d = exp2(float(e - 24));
    if (floor(m / d + 0.5) >= 512.0) {
        e++;
        d *= 2.0;
    }
    const uvec3 q = uvec3(min(floor(c / d + 0.5), vec3(511.0)));
    return q.r | (q.g << 9u) | (q.b << 18u) | (uint(e) << 27u);
}

vec3 gbuffer_unpack_rgb9e5(uint p_v) {
    const vec3 q = vec3(uvec3(p_v, p_v >> 9u, p_v >> 18u) & 0x1FFu);
    return q * exp2(float(int(p_v >> 27u) - 24));
}

#endif
