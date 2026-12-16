#ifndef GI_RESTIR_GLSL
#define GI_RESTIR_GLSL

const uint RESTIR_NO_NORMAL = 0x80008000u;
const float RESTIR_SKY_DISTANCE = 10000.0;
const float RESTIR_JACOBIAN_MAX = 10.0;
const float RESTIR_PLANE_TOLERANCE = 0.05;
const float RESTIR_PLANE_MIN = 0.05;
const float RESTIR_NORMAL_MIN = 0.9;
const float RESTIR_PI = 3.14159265359;
const vec3 RESTIR_LUMA = vec3(0.2126, 0.7152, 0.0722);

struct GiReservoir {
    vec3 hit;
    uint hit_normal;
    vec3 radiance;
    float m;
    float w;
    vec3 receiver;
    uint receiver_normal;
};

uint restir_pack_normal(vec3 p_n) {
    return packSnorm2x16(gbuffer_encode_normal(p_n) * 2.0 - 1.0);
}

vec3 restir_unpack_normal(uint p_v) {
    return gbuffer_decode_normal(unpackSnorm2x16(p_v) * 0.5 + 0.5);
}

GiReservoir restir_empty() {
    GiReservoir r;
    r.hit = vec3(0.0);
    r.hit_normal = RESTIR_NO_NORMAL;
    r.radiance = vec3(0.0);
    r.m = 0.0;
    r.w = 0.0;
    r.receiver = vec3(0.0);
    r.receiver_normal = 0u;
    return r;
}

GiReservoir restir_load(uvec4 p_a, uvec4 p_b, uvec4 p_c) {
    GiReservoir r;
    r.hit = uintBitsToFloat(p_a.xyz);
    r.hit_normal = p_a.w;
    const vec2 bm = unpackHalf2x16(p_b.y);
    r.radiance = vec3(unpackHalf2x16(p_b.x), bm.x);
    r.m = bm.y;
    r.w = uintBitsToFloat(p_b.z);
    r.receiver_normal = p_b.w;
    r.receiver = uintBitsToFloat(p_c.xyz);
    return r;
}

void restir_store(GiReservoir p_r, out uvec4 r_a, out uvec4 r_b, out uvec4 r_c) {
    r_a = uvec4(floatBitsToUint(p_r.hit), p_r.hit_normal);
    r_b = uvec4(packHalf2x16(p_r.radiance.rg), packHalf2x16(vec2(p_r.radiance.b, p_r.m)), floatBitsToUint(p_r.w), p_r.receiver_normal);
    r_c = uvec4(floatBitsToUint(p_r.receiver), 0u);
}

float restir_cos(vec3 p_receiver, vec3 p_n, vec3 p_hit) {
    const vec3 d = p_hit - p_receiver;
    const float len = length(d);
    return len > 1e-6 ? max(dot(p_n, d / len), 0.0) : 0.0;
}

float restir_target(vec3 p_radiance, vec3 p_receiver, vec3 p_n, vec3 p_hit) {
    return dot(p_radiance, RESTIR_LUMA) * restir_cos(p_receiver, p_n, p_hit);
}

float restir_jacobian(GiReservoir p_from, vec3 p_receiver) {
    if (p_from.hit_normal == RESTIR_NO_NORMAL) return 1.0;
    const vec3 n = restir_unpack_normal(p_from.hit_normal);
    const vec3 vf = p_from.receiver - p_from.hit;
    const vec3 vq = p_receiver - p_from.hit;
    const float df = dot(vf, vf);
    const float dq = dot(vq, vq);
    if (df < 1e-8 || dq < 1e-8) return 0.0;
    const float cf = abs(dot(n, vf)) * inversesqrt(df);
    const float cq = abs(dot(n, vq)) * inversesqrt(dq);
    if (cf < 1e-4) return 0.0;
    const float j = (cq / cf) * (df / dq);
    return j > RESTIR_JACOBIAN_MAX || j < 1.0 / RESTIR_JACOBIAN_MAX ? 0.0 : j;
}

bool restir_similar(GiReservoir p_r, vec3 p_receiver, vec3 p_n, float p_depth) {
    if (p_r.m <= 0.0) return false;
    if (dot(restir_unpack_normal(p_r.receiver_normal), p_n) < RESTIR_NORMAL_MIN) return false;
    return abs(dot(p_n, p_r.receiver - p_receiver)) < p_depth * RESTIR_PLANE_TOLERANCE + RESTIR_PLANE_MIN;
}

void restir_merge(inout GiReservoir r_r, inout float r_wsum, GiReservoir p_s, vec3 p_receiver, vec3 p_n, float p_m, float p_u) {
    const float j = restir_jacobian(p_s, p_receiver);
    if (j <= 0.0) return;
    const float w = restir_target(p_s.radiance, p_receiver, p_n, p_s.hit) / j * p_s.w * p_m;
    r_r.m += p_m;
    if (!(w > 0.0) || isinf(w)) return;
    r_wsum += w;
    if (p_u * r_wsum < w) {
        r_r.hit = p_s.hit;
        r_r.hit_normal = p_s.hit_normal;
        r_r.radiance = p_s.radiance;
    }
}

void restir_finish(inout GiReservoir r_r, float p_wsum) {
    const float t = restir_target(r_r.radiance, r_r.receiver, restir_unpack_normal(r_r.receiver_normal), r_r.hit);
    r_r.w = t > 0.0 && r_r.m > 0.0 ? p_wsum / (r_r.m * t) : 0.0;
}

vec3 restir_estimate(GiReservoir p_r) {
    return p_r.radiance * (restir_cos(p_r.receiver, restir_unpack_normal(p_r.receiver_normal), p_r.hit) / RESTIR_PI) * p_r.w;
}

#endif
