#ifndef VOLUMETRICS_GLSL
#define VOLUMETRICS_GLSL

#include "common/sky.glsl"

const float VOL_EARTH = 6360000.0;
const float VOL_SHAPE_TILE = 4000.0;
const float VOL_DETAIL_TILE = 300.0;
const float VOL_WEATHER_TILE = 30000.0;
const float VOL_FOG_NOISE_TILE = 60.0;
const float VOL_FOG_NOISE_WIND = 0.25;
const float VOL_CLOUD_EXTINCTION = 0.04;
const float VOL_COVERAGE_GAIN = 2.0;
const float VOL_DETAIL_EROSION = 0.35;
const float VOL_FOG_ALBEDO = 0.95;

float vol_remap(float p_v, float p_lo, float p_hi, float p_a, float p_b) {
    return p_a + (p_v - p_lo) / max(p_hi - p_lo, 1e-5) * (p_b - p_a);
}

float vol_height(vec3 p_camera, vec3 p_pos) {
    const vec2 d = p_pos.xz - p_camera.xz;
    const float y = p_pos.y;
    const float r2 = dot(d, d);
    return (r2 + y * y + 2.0 * VOL_EARTH * y) / (sqrt(r2 + (y + VOL_EARTH) * (y + VOL_EARTH)) + VOL_EARTH);
}

bool vol_sphere(float p_y, float p_dy, float p_h, out float r_near, out float r_far) {
    const float b = (VOL_EARTH + p_y) * p_dy;
    const float c = (p_h - p_y) * (2.0 * VOL_EARTH + p_h + p_y);
    const float disc = b * b + c;
    r_near = 0.0;
    r_far = 0.0;
    if (disc < 0.0) return false;
    const float s = sqrt(disc);
    const float q = b >= 0.0 ? -(b + s) : -(b - s);
    const float t0 = q;
    const float t1 = abs(q) > 1e-6 ? -c / q : 0.0;
    r_near = min(t0, t1);
    r_far = max(t0, t1);
    return true;
}

bool vol_cloud_range(float p_y, float p_dy, float p_bottom, float p_top, out float r_start, out float r_end) {
    r_start = 0.0;
    r_end = 0.0;
    float n, f;
    if (p_y < p_bottom) {
        if (vol_sphere(p_y, p_dy, 0.0, n, f) && n > 0.0) return false;
        if (!vol_sphere(p_y, p_dy, p_bottom, n, f)) return false;
        r_start = f;
        if (!vol_sphere(p_y, p_dy, p_top, n, f)) return false;
        r_end = f;
        return r_end > r_start;
    }
    if (p_y <= p_top) {
        if (vol_sphere(p_y, p_dy, p_bottom, n, f) && n > 0.0) r_end = n;
        else if (vol_sphere(p_y, p_dy, p_top, n, f)) r_end = f;
        return r_end > 0.0;
    }
    if (!vol_sphere(p_y, p_dy, p_top, n, f) || n <= 0.0) return false;
    r_start = n;
    float bn, bf;
    r_end = vol_sphere(p_y, p_dy, p_bottom, bn, bf) && bn > 0.0 ? bn : f;
    return r_end > r_start;
}

vec3 vol_wind(DirectLightBuffer p_light) {
    return vec3(p_light.cloud_wind.x, 0.0, p_light.cloud_wind.y);
}

vec4 vol_weather(DirectLightBuffer p_light, vec2 p_xz) {
    return textureLod(sampler2D(u_sky_textures[nonuniformEXT(p_light.noise_weather)], u_sky_samplers[nonuniformEXT(p_light.noise_sampler)]), (p_xz + p_light.cloud_wind.xy) / VOL_WEATHER_TILE, 0.0);
}

vec4 vol_shape(DirectLightBuffer p_light, vec3 p_pos) {
    return textureLod(sampler3D(u_sky_textures3d[nonuniformEXT(p_light.noise_shape)], u_sky_samplers[nonuniformEXT(p_light.noise_sampler)]), (p_pos + vol_wind(p_light)) / VOL_SHAPE_TILE, 0.0);
}

vec4 vol_detail(DirectLightBuffer p_light, vec3 p_pos, float p_tile, float p_wind) {
    return textureLod(sampler3D(u_sky_textures3d[nonuniformEXT(p_light.noise_detail)], u_sky_samplers[nonuniformEXT(p_light.noise_sampler)]), (p_pos + vol_wind(p_light) * p_wind) / p_tile, 0.0);
}

float vol_cloud_profile(float p_h, float p_type) {
    const float top = mix(0.35, 1.0, p_type);
    return smoothstep(0.0, 0.08, p_h) * (1.0 - smoothstep(top * 0.55, top, p_h));
}

float vol_cloud_density(DirectLightBuffer p_light, vec3 p_pos, float p_height, bool p_detail) {
    const vec4 params = p_light.cloud_params;
    const float h = (p_height - params.x) / max(params.y - params.x, 1.0);
    if (h <= 0.0 || h >= 1.0) return 0.0;
    const vec4 w = vol_weather(p_light, p_pos.xz);
    const float coverage = clamp(w.r + (params.z - 0.5) * VOL_COVERAGE_GAIN, 0.0, 1.0);
    if (coverage <= 0.0) return 0.0;
    const float profile = vol_cloud_profile(h, w.g);
    if (profile <= 0.0) return 0.0;
    const vec4 s = vol_shape(p_light, p_pos);
    const float fbm = s.g * 0.625 + s.b * 0.25 + s.a * 0.125;
    float base = vol_remap(s.r, fbm - 1.0, 1.0, 0.0, 1.0) * profile;
    base = clamp(vol_remap(base, 1.0 - coverage, 1.0, 0.0, 1.0), 0.0, 1.0) * coverage;
    if (base <= 0.0) return 0.0;
    if (p_detail) {
        const vec4 d = vol_detail(p_light, p_pos, VOL_DETAIL_TILE, 1.0);
        const float dfbm = d.r * 0.625 + d.g * 0.25 + d.b * 0.125;
        const float erode = mix(dfbm, 1.0 - dfbm, clamp(h * 10.0, 0.0, 1.0));
        base = vol_remap(base, erode * VOL_DETAIL_EROSION, 1.0, 0.0, 1.0);
    }
    return max(base, 0.0) * params.w;
}

float vol_fog_density(DirectLightBuffer p_light, vec3 p_pos) {
    const vec4 fog = p_light.fog_params;
    float d = fog.x * exp(clamp(-fog.z * (p_pos.y - fog.y), -SKY_FOG_EXPONENT, SKY_FOG_EXPONENT * 0.25));
    const float amount = p_light.fog_params2.y;
    if (amount > 0.0 && p_light.noise_detail != SKY_NONE) {
        const vec4 n = vol_detail(p_light, p_pos, VOL_FOG_NOISE_TILE, VOL_FOG_NOISE_WIND);
        const float f = n.r * 0.625 + n.g * 0.25 + n.b * 0.125;
        d *= mix(1.0, smoothstep(0.25, 0.85, f) * 2.0, amount);
    }
    return d;
}

#endif
