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
    float _pad;
    mat4 cascade_view_proj[SUN_CASCADE_COUNT];
    vec4 cascade_params[SUN_CASCADE_COUNT];
    vec4 cascade_planes[SUN_CASCADE_COUNT * SUN_CASCADE_MAX_PLANES];
    uint cascade_plane_count[SUN_CASCADE_COUNT];
    uint _pad_planes[2];
};

#endif
