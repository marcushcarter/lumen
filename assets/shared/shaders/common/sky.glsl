#ifndef SKY_GLSL
#define SKY_GLSL

#include "common/direct_light.glsl"
#include "common/atmosphere.glsl"

layout(set = 0, binding = 0) uniform texture2D u_sky_textures[];
layout(set = 0, binding = 0) uniform texture3D u_sky_textures3d[];
layout(set = 0, binding = 2) uniform sampler u_sky_samplers[];

const float SKY_PI = 3.14159265359;
const vec3 SKY_ZENITH = vec3(0.25, 0.45, 0.85);
const vec3 SKY_HORIZON = vec3(0.7, 0.8, 0.95);
const vec3 SKY_GROUND = vec3(0.12);
const float SKY_GRADIENT_STRENGTH = 0.35;
const float SKY_SUN_DISK_GAIN = 20.0;
const float SKY_SUN_DISK_EDGE = 0.15;
const uint SKY_NONE = 0xFFFFFFFFu;
const float SKY_MOON_ALBEDO = 0.12;
const float SKY_STAR_CELLS = 320.0;
const float SKY_STAR_DENSITY = 0.006;
const float SKY_STAR_RATIO = 4.0e-7;
const float SKY_STAR_SIZE = 0.22;

float sky_luminance(vec3 p_rgb) {
    return dot(p_rgb, vec3(0.2126, 0.7152, 0.0722));
}

float sky_sun_scale(vec3 p_illuminance) {
    return max(max(p_illuminance.r, max(p_illuminance.g, p_illuminance.b)), 1e-6) / SKY_PI;
}

vec3 sky_gradient(vec3 p_dir) {
    if (p_dir.y < 0.0) return SKY_GROUND;
    return mix(SKY_HORIZON, SKY_ZENITH, sqrt(clamp(p_dir.y, 0.0, 1.0)));
}

vec3 sky_radiance(DirectLightBuffer p_light, vec3 p_dir) {
    const uint lut = p_light.sky_view_lut;
    if (lut == SKY_NONE) return sky_gradient(p_dir) * SKY_GRADIENT_STRENGTH * sky_sun_scale(p_light.illuminance);
    const vec2 uv = atmo_sky_view_uv(p_light.camera_radius, p_dir);
    return textureLod(sampler2D(u_sky_textures[nonuniformEXT(lut)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), uv, 0.0).rgb;
}

vec3 sky_specular(DirectLightBuffer p_light, vec3 p_dir, float p_roughness) {
    const uint lut = p_light.sky_specular_lut;
    if (lut == SKY_NONE) return sky_radiance(p_light, p_dir);
    const float lod = sqrt(clamp(p_roughness, 0.0, 1.0)) * (ATMO_SPECULAR_MIPS - 1.0);
    return textureLod(sampler2D(u_sky_textures[nonuniformEXT(lut)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), atmo_oct_encode(p_dir), lod).rgb;
}

vec3 sky_transmittance(DirectLightBuffer p_light, vec3 p_dir) {
    const vec3 origin = vec3(0.0, p_light.camera_radius, 0.0);
    if (atmo_ray_sphere(origin, p_dir, ATMO_BOTTOM) > 0.0) return vec3(0.0);
    const uint lut = p_light.transmittance_lut;
    if (lut == SKY_NONE) return vec3(1.0);
    return textureLod(sampler2D(u_sky_textures[nonuniformEXT(lut)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), atmo_transmittance_uv(p_light.camera_radius, p_dir.y), 0.0).rgb;
}

vec3 sky_hash3(vec3 p_p) {
    vec3 p = fract(p_p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

float sky_disk_r(vec3 p_dir, vec3 p_center, float p_radius) {
    const float c = dot(p_dir, p_center);
    return sqrt(max(1.0 - c, 0.0) / max(1.0 - cos(p_radius), 1e-9));
}

float sky_disk_coverage(float p_r) {
    return 1.0 - smoothstep(1.0 - SKY_SUN_DISK_EDGE, 1.0 + SKY_SUN_DISK_EDGE, p_r);
}

vec3 sky_sun_disk(DirectLightBuffer p_light, vec3 p_dir) {
    const vec3 to_sun = -p_light.sky_sun_direction;
    const float r = sky_disk_r(p_dir, to_sun, p_light.sun_disk_radius);
    if (r >= 1.0 + SKY_SUN_DISK_EDGE) return vec3(0.0);
    const float limb = sqrt(max(1.0 - min(r, 1.0) * min(r, 1.0), 0.0));
    return p_light.sun_toa * sky_transmittance(p_light, to_sun) * (SKY_SUN_DISK_GAIN * sky_disk_coverage(r) * (0.4 + 0.6 * limb));
}

vec3 sky_moon_disk(DirectLightBuffer p_light, vec3 p_dir) {
    const vec3 to_moon = -p_light.moon_direction;
    const float r = sky_disk_r(p_dir, to_moon, p_light.moon_disk_radius);
    if (r >= 1.0 + SKY_SUN_DISK_EDGE) return vec3(0.0);
    return p_light.sun_toa * sky_transmittance(p_light, to_moon) * (SKY_MOON_ALBEDO / SKY_PI * sky_disk_coverage(r));
}

vec3 sky_stars(DirectLightBuffer p_light, vec3 p_dir) {
    if (p_dir.y <= 0.0) return vec3(0.0);
    const vec3 c = vec3(dot(p_light.star_frame[0].xyz, p_dir), dot(p_light.star_frame[1].xyz, p_dir), dot(p_light.star_frame[2].xyz, p_dir));
    const vec3 a = abs(c);
    const float m = max(a.x, max(a.y, a.z));
    vec2 uv;
    float face;
    if (m == a.x) { uv = c.yz / c.x; face = c.x > 0.0 ? 0.0 : 1.0; }
    else if (m == a.y) { uv = c.xz / c.y; face = c.y > 0.0 ? 2.0 : 3.0; }
    else { uv = c.xy / c.z; face = c.z > 0.0 ? 4.0 : 5.0; }
    const vec2 g = (uv * 0.5 + 0.5) * SKY_STAR_CELLS;
    const vec2 cell = floor(g);
    const vec3 h = sky_hash3(vec3(cell, face));
    if (h.x > SKY_STAR_DENSITY) return vec3(0.0);
    const vec2 center = cell + 0.2 + 0.6 * h.yz;
    const float d = length(g - center);
    const float core = exp(-d * d / (SKY_STAR_SIZE * SKY_STAR_SIZE));
    const float magnitude = pow(h.y, 6.0) * 30.0 + 0.4;
    const vec3 tint = mix(vec3(1.0, 0.82, 0.62), vec3(0.72, 0.84, 1.0), h.z);
    return p_light.sun_toa * sky_transmittance(p_light, p_dir) * (SKY_STAR_RATIO * magnitude * core) * tint;
}

vec3 sky_background(DirectLightBuffer p_light, vec3 p_dir) {
    return sky_radiance(p_light, p_dir) + sky_sun_disk(p_light, p_dir) + sky_moon_disk(p_light, p_dir) + sky_stars(p_light, p_dir);
}

vec3 sky_ambient(DirectLightBuffer p_light, vec3 p_n) {
    const uint lut = p_light.ambient_lut;
    if (lut == SKY_NONE) return mix(SKY_GROUND, SKY_ZENITH, p_n.y * 0.5 + 0.5) * SKY_GRADIENT_STRENGTH * sky_sun_scale(p_light.illuminance);
    const vec3 up = texelFetch(u_sky_textures[nonuniformEXT(lut)], ivec2(0, 0), 0).rgb;
    const vec3 side = texelFetch(u_sky_textures[nonuniformEXT(lut)], ivec2(1, 0), 0).rgb;
    const vec3 down = texelFetch(u_sky_textures[nonuniformEXT(lut)], ivec2(2, 0), 0).rgb;
    return p_n.y >= 0.0 ? mix(side, up, p_n.y) : mix(side, down, -p_n.y);
}

vec4 sky_aerial(DirectLightBuffer p_light, vec2 p_uv, float p_distance) {
    const uint lut = p_light.aerial_lut;
    if (lut == SKY_NONE) return vec4(0.0, 0.0, 0.0, 1.0);
    const float slice = atmo_aerial_slice(p_distance * 0.001);
    const vec4 ap = textureLod(sampler3D(u_sky_textures3d[nonuniformEXT(lut)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), vec3(p_uv, slice), 0.0);
    const float fade = clamp(slice * ATMO_AERIAL_SIZE * 2.0, 0.0, 1.0);
    return mix(vec4(0.0, 0.0, 0.0, 1.0), ap, fade);
}

vec3 sky_apply_aerial(DirectLightBuffer p_light, vec3 p_color, vec2 p_uv, float p_distance, float p_exposure) {
    const vec4 ap = sky_aerial(p_light, p_uv, p_distance);
    return p_color * ap.a + ap.rgb * p_exposure;
}

const float SKY_FROXEL_Z = 64.0;
const float SKY_FOG_TAIL = 30000.0;
const float SKY_FOG_EXPONENT = 60.0;
const float SKY_INFINITY = 1e30;
const float SKY_SHADOW_MIN_ELEVATION = 0.05;

float sky_hg(float p_cos, float p_g) {
    const float g2 = p_g * p_g;
    return (1.0 - g2) / (4.0 * SKY_PI * pow(max(1.0 + g2 - 2.0 * p_g * p_cos, 1e-4), 1.5));
}

vec3 sky_fog_ambient(DirectLightBuffer p_light) {
    return sky_ambient(p_light, normalize(vec3(0.0, 0.5, 1.0)));
}

float sky_cloud_shadow(DirectLightBuffer p_light, vec3 p_world) {
    if (p_light.cloud_shadow == SKY_NONE) return 1.0;
    const vec3 l = -p_light.direction;
    const float ly = max(l.y, SKY_SHADOW_MIN_ELEVATION);
    const vec2 ground = p_world.xz - l.xz * (p_world.y / ly);
    const vec4 rect = p_light.cloud_shadow_rect;
    const vec2 uv = (ground - rect.xy) / rect.z + 0.5;
    const vec2 edge = abs(uv - 0.5) * 2.0;
    const float fade = 1.0 - smoothstep(0.8, 1.0, max(edge.x, edge.y));
    if (fade <= 0.0) return 1.0;
    const float t = textureLod(sampler2D(u_sky_textures[nonuniformEXT(p_light.cloud_shadow)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), uv, 0.0).r;
    return mix(1.0, t, fade);
}

vec3 sky_apply_clouds(DirectLightBuffer p_light, vec3 p_color, vec2 p_uv, float p_distance, float p_exposure) {
    if (p_light.cloud_color == SKY_NONE) return p_color;
    const float depth = textureLod(sampler2D(u_sky_textures[nonuniformEXT(p_light.cloud_depth)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), p_uv, 0.0).r;
    if (p_distance < depth) return p_color;
    const vec4 c = textureLod(sampler2D(u_sky_textures[nonuniformEXT(p_light.cloud_color)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), p_uv, 0.0);
    return p_color * c.a + c.rgb * p_exposure;
}

vec3 sky_fog_tail(DirectLightBuffer p_light, vec3 p_dir, vec3 p_camera, float p_start, float p_end, out float r_transmittance) {
    r_transmittance = 1.0;
    const float len = p_end - p_start;
    if (len <= 0.0) return vec3(0.0);
    const vec4 fog = p_light.fog_params;
    const float y0 = p_camera.y + p_dir.y * p_start;
    const float base = fog.x * exp(clamp(-fog.z * (y0 - fog.y), -SKY_FOG_EXPONENT, SKY_FOG_EXPONENT * 0.25));
    const float kd = clamp(fog.z * p_dir.y * len, -SKY_FOG_EXPONENT * 0.25, SKY_FOG_EXPONENT);
    const float depth = abs(kd) > 1e-4 ? base * len * (1.0 - exp(-kd)) / kd : base * len;
    r_transmittance = exp(-depth);
    const vec3 lit = p_light.illuminance * sky_hg(dot(p_dir, -p_light.direction), fog.w) + sky_fog_ambient(p_light);
    return lit * (1.0 - r_transmittance);
}

vec3 sky_apply_fog(DirectLightBuffer p_light, vec3 p_color, vec2 p_uv, vec3 p_dir, vec3 p_camera, float p_distance, float p_exposure) {
    if (p_light.fog_volume == SKY_NONE) return p_color;
    const float far = p_light.fog_params2.x;
    vec3 color = p_color;
    if (p_distance > far) {
        float t;
        const vec3 tail = sky_fog_tail(p_light, p_dir, p_camera, far, min(p_distance, SKY_FOG_TAIL), t);
        color = color * t + tail * p_exposure;
    }
    const float w = sqrt(clamp(p_distance / far, 0.0, 1.0)) - 0.5 / SKY_FROXEL_Z;
    const vec4 f = textureLod(sampler3D(u_sky_textures3d[nonuniformEXT(p_light.fog_volume)], u_sky_samplers[nonuniformEXT(p_light.sky_sampler)]), vec3(p_uv, max(w, 0.5 / SKY_FROXEL_Z)), 0.0);
    return color * f.a + f.rgb * p_exposure;
}

vec3 sky_apply_volumetrics(DirectLightBuffer p_light, vec3 p_color, vec2 p_uv, vec3 p_dir, vec3 p_camera, float p_distance, float p_exposure) {
    vec3 color = sky_apply_aerial(p_light, p_color, p_uv, p_distance, p_exposure);
    color = sky_apply_clouds(p_light, color, p_uv, p_distance, p_exposure);
    return sky_apply_fog(p_light, color, p_uv, p_dir, p_camera, p_distance, p_exposure);
}

vec3 sky_apply_sky(DirectLightBuffer p_light, vec3 p_color, vec2 p_uv, vec3 p_dir, vec3 p_camera, float p_exposure) {
    const vec3 color = sky_apply_clouds(p_light, p_color, p_uv, SKY_INFINITY, p_exposure);
    return sky_apply_fog(p_light, color, p_uv, p_dir, p_camera, SKY_INFINITY, p_exposure);
}

#endif
