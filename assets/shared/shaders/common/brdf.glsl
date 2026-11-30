#ifndef BRDF_GLSL
#define BRDF_GLSL

const float BRDF_PI = 3.14159265359;
const float BRDF_ALPHA_MIN = 0.002;
const vec3 BRDF_DIELECTRIC_F0 = vec3(0.04);
const vec3 BRDF_LUMA = vec3(0.2126, 0.7152, 0.0722);

vec3 brdf_f0(vec3 p_albedo, float p_metallic) {
    return mix(BRDF_DIELECTRIC_F0, p_albedo, p_metallic);
}

float brdf_alpha(float p_roughness, float p_min) {
    return max(p_roughness * p_roughness, max(BRDF_ALPHA_MIN, p_min));
}

vec3 brdf_fresnel(vec3 p_f0, float p_cos) {
    return p_f0 + (1.0 - p_f0) * pow(1.0 - clamp(p_cos, 0.0, 1.0), 5.0);
}

float brdf_g1(float p_cos, float p_alpha) {
    const float a2 = p_alpha * p_alpha;
    return 2.0 * p_cos / (p_cos + sqrt(a2 + (1.0 - a2) * p_cos * p_cos));
}

vec3 brdf_specular(vec3 p_n, vec3 p_v, vec3 p_l, vec3 p_f0, float p_alpha) {
    const vec3 h = normalize(p_l + p_v);
    const float n_dot_l = max(dot(p_n, p_l), 0.0);
    const float n_dot_v = max(dot(p_n, p_v), 1e-4);
    const float n_dot_h = max(dot(p_n, h), 0.0);
    const float v_dot_h = max(dot(p_v, h), 0.0);
    const float a2 = p_alpha * p_alpha;
    const float d_den = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
    const float d = a2 / (BRDF_PI * d_den * d_den);
    const float vis = 0.5 / (n_dot_l * sqrt(n_dot_v * n_dot_v * (1.0 - a2) + a2) + n_dot_v * sqrt(n_dot_l * n_dot_l * (1.0 - a2) + a2) + 1e-6);
    return d * vis * brdf_fresnel(p_f0, v_dot_h);
}

vec3 brdf_env(vec3 p_f0, float p_roughness, float p_n_dot_v) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    const vec4 r = p_roughness * c0 + c1;
    const float a004 = min(r.x * r.x, exp2(-9.28 * p_n_dot_v)) * r.x + r.y;
    const vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return p_f0 * ab.x + ab.y;
}

vec3 brdf_sample_half(vec3 p_n, float p_alpha, float p_u, float p_v) {
    const float a2 = p_alpha * p_alpha;
    const float phi = 2.0 * BRDF_PI * p_u;
    const float cos_t = sqrt((1.0 - p_v) / (1.0 + (a2 - 1.0) * p_v));
    const float sin_t = sqrt(max(1.0 - cos_t * cos_t, 0.0));
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * (sin_t * cos(phi)) + b * (sin_t * sin(phi)) + p_n * cos_t);
}

#endif
