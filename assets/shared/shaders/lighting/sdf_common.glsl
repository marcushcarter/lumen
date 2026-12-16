#ifndef SDF_COMMON_GLSL
#define SDF_COMMON_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require

const uint SDF_LEVELS = 5u;
const float SDF_MAX_DISTANCE = 4000.0;

struct SdfLevel {
    vec3 min;
    float voxel;
    vec3 max;
    float band;
    uint distance_index;
    uint material_index;
    uint _pad0;
    uint _pad1;
};

layout(buffer_reference, scalar) readonly buffer SdfClipmapBuffer {
    uint level_count;
    uint valid_mask;
    uint sampler_index;
    uint resolution;
    SdfLevel levels[SDF_LEVELS];
};

struct SdfInstance {
    vec4 rows[3];
    vec3 box_min;
    float scale;
    vec3 box_max;
    uint sdf;
    uint slot_base;
    uint tint;
    uint slot_count;
    uint _pad0;
};

const uint SDF_MATERIAL_NONE = 0xFFFFFFFFu;
const uint SDF_MATERIAL_TERRAIN = 0xFFFFFFFEu;
const vec3 SDF_TERRAIN_ALBEDO = vec3(1.0);
const uint SDF_MATERIAL_INDEX_MASK = 0xFFFFFu;
const uint SDF_MATERIAL_TINT_SHIFT = 20u;

layout(buffer_reference, scalar) readonly buffer SdfInstanceBuffer { SdfInstance data[]; };

bool sdf_bound(SdfClipmapBuffer p_c) {
    return any(notEqual(uvec2(p_c), uvec2(0u)));
}

#endif
