#ifndef RT_GI_RESTIR_GLSL
#define RT_GI_RESTIR_GLSL

struct GiReservoir {
    vec3 origin;
    float W;
    vec3 hit;
    uint normal;
    uint radiance_rg;
    uint radiance_b_info;
    uint albedo;
    float M;
};

layout(buffer_reference, scalar) buffer GiReservoirBuffer { GiReservoir data[]; };

const uint GI_RES_AGE_MASK = 0x1FFFu;
const uint GI_RES_BACK = 0x2000u;
const uint GI_RES_SKY = 0x4000u;
const float GI_RES_JACOBIAN_MAX = 10.0;
const vec3 GI_RES_LUMA = vec3(0.2126, 0.7152, 0.0722);

GiReservoir gi_res_empty() {
    GiReservoir r;
    r.origin = vec3(0.0);
    r.W = 0.0;
    r.hit = vec3(0.0);
    r.normal = 0u;
    r.radiance_rg = 0u;
    r.radiance_b_info = 0u;
    r.albedo = 0u;
    r.M = 0.0;
    return r;
}

vec3 gi_res_radiance(GiReservoir p_r) {
    return vec3(unpackHalf2x16(p_r.radiance_rg), unpackHalf2x16(p_r.radiance_b_info).x);
}

uint gi_res_info(GiReservoir p_r) {
    return p_r.radiance_b_info >> 16u;
}

void gi_res_set(inout GiReservoir r_r, vec3 p_radiance, uint p_info) {
    r_r.radiance_rg = packHalf2x16(p_radiance.rg);
    r_r.radiance_b_info = (packHalf2x16(vec2(p_radiance.b, 0.0)) & 0xFFFFu) | (p_info << 16u);
}

vec3 gi_res_normal(GiReservoir p_r) {
    return gbuffer_decode_normal(unpackUnorm2x16(p_r.normal));
}

vec3 gi_res_albedo(GiReservoir p_r) {
    const vec3 a = unpackUnorm4x8(p_r.albedo).rgb;
    return a * a;
}

uint gi_res_pack_albedo(vec3 p_albedo) {
    return packUnorm4x8(vec4(sqrt(clamp(p_albedo, vec3(0.0), vec3(1.0))), 0.0));
}

vec3 gi_res_direction(GiReservoir p_r, vec3 p_pos) {
    if ((gi_res_info(p_r) & GI_RES_SKY) != 0u) return p_r.hit;
    const vec3 d = p_r.hit - p_pos;
    const float l = dot(d, d);
    return l > 1e-12 ? d * inversesqrt(l) : vec3(0.0);
}

float gi_res_target(vec3 p_radiance, vec3 p_dir, vec3 p_n) {
    return dot(p_radiance, GI_RES_LUMA) * max(dot(p_dir, p_n), 0.0);
}

float gi_res_jacobian(GiReservoir p_r, vec3 p_pos) {
    if ((gi_res_info(p_r) & GI_RES_SKY) != 0u) return 1.0;
    const vec3 ns = gi_res_normal(p_r);
    const vec3 vq = p_r.origin - p_r.hit;
    const vec3 vr = p_pos - p_r.hit;
    const float lq = dot(vq, vq);
    const float lr = dot(vr, vr);
    if (lq < 1e-8 || lr < 1e-8) return 0.0;
    const float cq = abs(dot(ns, vq)) * inversesqrt(lq);
    const float cr = abs(dot(ns, vr)) * inversesqrt(lr);
    if (cq < 1e-3) return 0.0;
    const float j = (cr / cq) * (lq / lr);
    return j > GI_RES_JACOBIAN_MAX ? 0.0 : j;
}

#endif
