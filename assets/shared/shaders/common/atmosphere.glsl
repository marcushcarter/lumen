#ifndef ATMOSPHERE_GLSL
#define ATMOSPHERE_GLSL

const float ATMO_PI = 3.14159265359;
const float ATMO_BOTTOM = 6360.0;
const float ATMO_TOP = 6460.0;
const vec3 ATMO_RAYLEIGH = vec3(5.802e-3, 13.558e-3, 33.1e-3);
const float ATMO_RAYLEIGH_HEIGHT = 8.0;
const float ATMO_MIE_SCATTER = 3.996e-3;
const float ATMO_MIE_EXTINCTION = 4.44e-3;
const float ATMO_MIE_HEIGHT = 1.2;
const float ATMO_MIE_G = 0.8;
const vec3 ATMO_OZONE = vec3(0.650e-3, 1.881e-3, 0.085e-3);
const float ATMO_OZONE_CENTER = 25.0;
const float ATMO_OZONE_WIDTH = 15.0;
const vec3 ATMO_GROUND_ALBEDO = vec3(0.3);
const vec2 ATMO_TRANSMITTANCE_SIZE = vec2(256.0, 64.0);
const vec2 ATMO_MULTI_SCATTER_SIZE = vec2(32.0, 32.0);
const vec2 ATMO_SKY_VIEW_SIZE = vec2(256.0, 128.0);
const float ATMO_AERIAL_SIZE = 32.0;
const float ATMO_AERIAL_MAX_KM = 32.0;
const float ATMO_SAMPLE_OFFSET = 0.3;

struct AtmoMedium {
    vec3 rayleigh;
    float mie;
    vec3 scattering;
    vec3 extinction;
};

AtmoMedium atmo_medium(float p_radius, float p_haze) {
    const float h = max(p_radius - ATMO_BOTTOM, 0.0);
    const float mie_density = exp(-h / ATMO_MIE_HEIGHT) * p_haze;
    const float ozone = max(0.0, 1.0 - abs(h - ATMO_OZONE_CENTER) / ATMO_OZONE_WIDTH);
    AtmoMedium m;
    m.rayleigh = ATMO_RAYLEIGH * exp(-h / ATMO_RAYLEIGH_HEIGHT);
    m.mie = ATMO_MIE_SCATTER * mie_density;
    m.scattering = m.rayleigh + vec3(m.mie);
    m.extinction = m.rayleigh + vec3(ATMO_MIE_EXTINCTION * mie_density) + ATMO_OZONE * ozone;
    return m;
}

float atmo_ray_sphere(vec3 p_origin, vec3 p_dir, float p_radius) {
    const float b = dot(p_origin, p_dir);
    const float c = dot(p_origin, p_origin) - p_radius * p_radius;
    const float disc = b * b - c;
    if (disc < 0.0) return -1.0;
    const float s = sqrt(disc);
    if (-b - s >= 0.0) return -b - s;
    if (-b + s >= 0.0) return -b + s;
    return -1.0;
}

float atmo_phase_rayleigh(float p_cos) {
    return 3.0 / (16.0 * ATMO_PI) * (1.0 + p_cos * p_cos);
}

float atmo_phase_mie(float p_cos) {
    const float g = ATMO_MIE_G;
    const float k = 3.0 / (8.0 * ATMO_PI) * (1.0 - g * g) / (2.0 + g * g);
    return k * (1.0 + p_cos * p_cos) / pow(max(1.0 + g * g - 2.0 * g * p_cos, 1e-4), 1.5);
}

float atmo_unit_to_sub(float p_u, float p_size) {
    return (p_u + 0.5 / p_size) * (p_size / (p_size + 1.0));
}

float atmo_sub_to_unit(float p_u, float p_size) {
    return (p_u - 0.5 / p_size) * (p_size / (p_size - 1.0));
}

vec2 atmo_transmittance_uv(float p_radius, float p_mu) {
    const float h = sqrt(ATMO_TOP * ATMO_TOP - ATMO_BOTTOM * ATMO_BOTTOM);
    const float rho = sqrt(max(p_radius * p_radius - ATMO_BOTTOM * ATMO_BOTTOM, 0.0));
    const float disc = p_radius * p_radius * (p_mu * p_mu - 1.0) + ATMO_TOP * ATMO_TOP;
    const float d = max(0.0, -p_radius * p_mu + sqrt(max(disc, 0.0)));
    const float d_min = ATMO_TOP - p_radius;
    const float d_max = rho + h;
    return vec2((d - d_min) / max(d_max - d_min, 1e-4), rho / h);
}

void atmo_transmittance_params(vec2 p_uv, out float r_radius, out float r_mu) {
    const float h = sqrt(ATMO_TOP * ATMO_TOP - ATMO_BOTTOM * ATMO_BOTTOM);
    const float rho = h * p_uv.y;
    r_radius = sqrt(rho * rho + ATMO_BOTTOM * ATMO_BOTTOM);
    const float d_min = ATMO_TOP - r_radius;
    const float d_max = rho + h;
    const float d = d_min + p_uv.x * (d_max - d_min);
    r_mu = d == 0.0 ? 1.0 : clamp((h * h - rho * rho - d * d) / (2.0 * r_radius * d), -1.0, 1.0);
}

vec2 atmo_multi_scatter_uv(float p_radius, float p_mu_s) {
    const vec2 uv = clamp(vec2(p_mu_s * 0.5 + 0.5, (p_radius - ATMO_BOTTOM) / (ATMO_TOP - ATMO_BOTTOM)), 0.0, 1.0);
    return vec2(atmo_unit_to_sub(uv.x, ATMO_MULTI_SCATTER_SIZE.x), atmo_unit_to_sub(uv.y, ATMO_MULTI_SCATTER_SIZE.y));
}

vec2 atmo_sky_view_uv(float p_radius, vec3 p_dir) {
    const float horizon = sqrt(max(p_radius * p_radius - ATMO_BOTTOM * ATMO_BOTTOM, 0.0));
    const float beta = acos(clamp(horizon / p_radius, -1.0, 1.0));
    const float zenith_horizon = ATMO_PI - beta;
    const float zenith = acos(clamp(p_dir.y, -1.0, 1.0));
    float v;
    if (zenith < zenith_horizon) {
        v = (1.0 - sqrt(max(1.0 - zenith / zenith_horizon, 0.0))) * 0.5;
    } else {
        v = sqrt(clamp((zenith - zenith_horizon) / beta, 0.0, 1.0)) * 0.5 + 0.5;
    }
    const float azimuth = atan(p_dir.z, p_dir.x);
    const float u = fract(azimuth / (2.0 * ATMO_PI) + 1.0);
    return vec2(u, atmo_unit_to_sub(v, ATMO_SKY_VIEW_SIZE.y));
}

vec3 atmo_sky_view_dir(vec2 p_uv, float p_radius) {
    const vec2 uv = vec2(p_uv.x, atmo_sub_to_unit(p_uv.y, ATMO_SKY_VIEW_SIZE.y));
    const float horizon = sqrt(max(p_radius * p_radius - ATMO_BOTTOM * ATMO_BOTTOM, 0.0));
    const float beta = acos(clamp(horizon / p_radius, -1.0, 1.0));
    const float zenith_horizon = ATMO_PI - beta;
    float zenith;
    if (uv.y < 0.5) {
        const float c = 1.0 - 2.0 * uv.y;
        zenith = zenith_horizon * (1.0 - c * c);
    } else {
        const float c = uv.y * 2.0 - 1.0;
        zenith = zenith_horizon + beta * c * c;
    }
    const float azimuth = uv.x * 2.0 * ATMO_PI;
    const float s = sin(zenith);
    return vec3(s * cos(azimuth), cos(zenith), s * sin(azimuth));
}

const float ATMO_SPECULAR_SIZE = 128.0;
const float ATMO_SPECULAR_MIPS = 6.0;

vec2 atmo_oct_encode(vec3 p_dir) {
    const vec3 n = p_dir / (abs(p_dir.x) + abs(p_dir.y) + abs(p_dir.z));
    vec2 p = n.xz;
    if (n.y < 0.0) p = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return p * 0.5 + 0.5;
}

vec3 atmo_oct_decode(vec2 p_uv) {
    const vec2 p = p_uv * 2.0 - 1.0;
    vec3 n = vec3(p.x, 1.0 - abs(p.x) - abs(p.y), p.y);
    if (n.y < 0.0) n.xz = (1.0 - abs(n.zx)) * vec2(n.x >= 0.0 ? 1.0 : -1.0, n.z >= 0.0 ? 1.0 : -1.0);
    return normalize(n);
}

float atmo_aerial_slice(float p_distance_km) {
    return sqrt(clamp(p_distance_km / ATMO_AERIAL_MAX_KM, 0.0, 1.0));
}

float atmo_aerial_distance(float p_slice) {
    return ATMO_AERIAL_MAX_KM * p_slice * p_slice;
}

#endif
