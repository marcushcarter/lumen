#ifndef DIRECT_LIGHT_GLSL
#define DIRECT_LIGHT_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint SUN_CASCADE_COUNT = 6u;
const uint SUN_CASCADE_MAX_PLANES = 16u;
const uint SUN_NEAR_FIELD = 0u;
const uint SUN_DYNAMIC0 = 1u;
const uint SUN_DYNAMIC1 = 2u;
const uint SUN_STATIC0 = 3u;
const uint SUN_STATIC1 = 4u;
const uint SUN_TERRAIN = 5u;

layout(buffer_reference, scalar) readonly buffer DirectLightBuffer {
    vec3 direction;
    float angular_radius;
    vec3 illuminance;
    uint sky_sampler;
    mat4 cascade_view_proj[SUN_CASCADE_COUNT];
    vec4 cascade_params[SUN_CASCADE_COUNT];
    vec4 cascade_planes[SUN_CASCADE_COUNT * SUN_CASCADE_MAX_PLANES];
    uint cascade_plane_count[SUN_CASCADE_COUNT];
    uint _pad_planes[2];
    vec3 sun_toa;
    float camera_radius;
    uint transmittance_lut;
    uint multi_scatter_lut;
    uint sky_view_lut;
    uint aerial_lut;
    uint ambient_lut;
    float haze;
    uint sky_specular_lut;
    float _pad_sky;
    vec3 sky_sun_direction;
    float sun_disk_radius;
    vec3 moon_direction;
    float moon_disk_radius;
    vec3 moon_toa;
    float light_scale;
    vec4 star_frame[3];
    vec4 fog_params;
    vec4 fog_params2;
    vec4 cloud_params;
    vec4 cloud_wind;
    vec4 cloud_shadow_rect;
    uint fog_volume;
    uint cloud_color;
    uint cloud_depth;
    uint cloud_shadow;
    uint noise_shape;
    uint noise_detail;
    uint noise_weather;
    uint noise_sampler;
};

#endif
