#pragma once
#include <cstdint>
#include <glm/glm.hpp>

namespace lumen {

using namespace glm;

static constexpr uint32_t MAX_INSTANCES = 64u * 1024;
static constexpr uint32_t MAX_CLUSTER_REFS = (1u << 22) - 1;
static constexpr uint32_t MAX_SKINNED_INSTANCES = 4u * 1024;
static constexpr uint32_t MAX_SKIN_JOINTS = 64u * 1024;
static constexpr uint32_t SKIN_NONE = 0xFFFFFFFFu;
static constexpr uint32_t INSTANCE_FLAG_PLAYER = 1u << 0;
static constexpr uint32_t SUN_CASCADE_COUNT = 6;
static constexpr uint32_t SUN_NEAR_FIELD = 0;
static constexpr uint32_t SUN_DYNAMIC0 = 1;
static constexpr uint32_t SUN_DYNAMIC1 = 2;
static constexpr uint32_t SUN_STATIC0 = 3;
static constexpr uint32_t SUN_STATIC1 = 4;
static constexpr uint32_t SUN_TERRAIN = 5;
static constexpr uint32_t SUN_DYNAMIC_COUNT = 2;
static constexpr uint32_t SUN_SHADOW_NONE = 0xFFFFFFFFu;
static constexpr uint32_t SUN_CASCADE_MAX_CLUSTERS = 128u * 1024;
static constexpr uint32_t SUN_CASCADE_MAX_PLANES = 16;
static constexpr uint32_t SUN_RECEIVER_SIZE = 128;
static constexpr uint32_t SUN_RECEIVER_LEVELS = 8;
static constexpr uint32_t SUN_RECEIVER_CELLS = (SUN_RECEIVER_SIZE * SUN_RECEIVER_SIZE * 4 - 1) / 3;

struct CameraUniform
{
    mat4 prev_view_proj;
    mat4 curr_view_proj;
    vec4 position;
    vec4 frustum_planes[6];
    float near_z;
    float far_z;
    float tan_half_fov_y;
    float pre_exposure;
    mat4 inv_view_proj;
    vec4 jitter;
    uint64_t skins;
    uint64_t joints;
};

struct DirectLight
{
    vec3 direction;
    float angular_radius;
    vec3 illuminance;
    uint32_t sky_sampler = UINT32_MAX;
    mat4 cascade_view_proj[SUN_CASCADE_COUNT] = { mat4(1.0f), mat4(1.0f), mat4(1.0f), mat4(1.0f), mat4(1.0f), mat4(1.0f) };
    vec4 cascade_params[SUN_CASCADE_COUNT] = {};
    vec4 cascade_planes[SUN_CASCADE_COUNT][SUN_CASCADE_MAX_PLANES] = {};
    uint32_t cascade_plane_count[SUN_CASCADE_COUNT] = {};
    uint32_t _pad_planes[2] = {};
    vec3 sun_toa = vec3(0.0f);
    float camera_radius = 0.0f;
    uint32_t transmittance_lut = UINT32_MAX;
    uint32_t multi_scatter_lut = UINT32_MAX;
    uint32_t sky_view_lut = UINT32_MAX;
    uint32_t aerial_lut = UINT32_MAX;
    uint32_t ambient_lut = UINT32_MAX;
    float haze = 1.0f;
    uint32_t sky_specular_lut = UINT32_MAX;
    float _pad_sky = 0.0f;
    vec3 sky_sun_direction = vec3(0.0f, -1.0f, 0.0f);
    float sun_disk_radius = 0.0f;
    vec3 moon_direction = vec3(0.0f, -1.0f, 0.0f);
    float moon_disk_radius = 0.0f;
    vec3 moon_toa = vec3(0.0f);
    float light_scale = 1.0f;
    vec4 star_frame[3] = { vec4(1.0f, 0.0f, 0.0f, 0.0f), vec4(0.0f, 1.0f, 0.0f, 0.0f), vec4(0.0f, 0.0f, 1.0f, 0.0f) };
    vec4 fog_params = vec4(0.0f);
    vec4 fog_params2 = vec4(0.0f);
    vec4 cloud_params = vec4(0.0f);
    vec4 cloud_wind = vec4(0.0f);
    vec4 cloud_shadow_rect = vec4(0.0f);
    uint32_t fog_volume = UINT32_MAX;
    uint32_t cloud_color = UINT32_MAX;
    uint32_t cloud_depth = UINT32_MAX;
    uint32_t cloud_shadow = UINT32_MAX;
    uint32_t noise_shape = UINT32_MAX;
    uint32_t noise_detail = UINT32_MAX;
    uint32_t noise_weather = UINT32_MAX;
    uint32_t noise_sampler = UINT32_MAX;
};

static_assert(sizeof(DirectLight) == 2336, "DirectLight layout changed");

struct SunShadowMapsGpu
{
    uint32_t index[SUN_CASCADE_COUNT];
    uint32_t sampler_index;
    uint32_t _pad;
};

struct Instance
{
    uint32_t mesh_id;
    uint32_t transform_id;
    uint32_t entity_id;
    uint32_t slot_base;
    uint32_t skin_id = SKIN_NONE;
    uint32_t flags = 0;
    uint32_t tint = 0xFFFFFFFFu;
};

inline uint32_t instance_tint(const vec4& p_tint)
{
    const vec4 c = glm::clamp(p_tint, vec4(0.0f), vec4(1.0f)) * 255.0f + 0.5f;
    return (uint32_t)c.x | ((uint32_t)c.y << 8) | ((uint32_t)c.z << 16) | ((uint32_t)c.w << 24);
}

struct TlasNode
{
    vec3 lo0;
    uint32_t child0;
    vec3 hi0;
    uint32_t child1;
    vec3 lo1;
    uint32_t _pad0;
    vec3 hi1;
    uint32_t _pad1;
};
static_assert(sizeof(TlasNode) == 64, "TlasNode must match the GPU TLAS node");

static constexpr uint32_t TLAS_LEAF_BIT = 0x80000000u;
static constexpr uint32_t TLAS_GROUP_SIZE = 256u;
static constexpr uint32_t TLAS_RADIX_BITS = 4u;
static constexpr uint32_t TLAS_RADIX_BINS = 1u << TLAS_RADIX_BITS;
static constexpr uint32_t TLAS_KEY_BITS = 32u;
static constexpr uint32_t TLAS_HEADER_WORDS = 16u;
static constexpr uint32_t TLAS_BOX_WORDS = 8u;

inline uint32_t tlas_groups(uint32_t p_count) { return (p_count + TLAS_GROUP_SIZE - 1) / TLAS_GROUP_SIZE; }

inline uint32_t tlas_scratch_words(uint32_t p_count)
{
    return TLAS_HEADER_WORDS + p_count * TLAS_BOX_WORDS + p_count * 4u + TLAS_RADIX_BINS * tlas_groups(p_count) + p_count * 2u + p_count;
}

struct TraceInstance
{
    vec4 world_to_local[3];
    uint32_t mesh_id;
    uint32_t slot_base;
    uint32_t tint;
    uint32_t skinned;
    uint32_t proxy;
    uint32_t _pad[3];
};
static_assert(sizeof(TraceInstance) == 80, "TraceInstance layout changed");

static constexpr uint32_t TRACE_VIEW_PROXY = 1;
static constexpr uint32_t TRACE_VIEW_SDF = 2;

static constexpr uint32_t SDF_CLIPMAP_LEVELS = 8;
static constexpr float SDF_MAX_DISTANCE = 2000.0f;
static constexpr uint32_t SDF_CLIPMAP_RESOLUTION = 128;
static constexpr float SDF_CLIPMAP_VOXEL = 0.25f;
static constexpr float SDF_CLIPMAP_BAND_VOXELS = 8.0f;
static constexpr uint32_t SDF_UPDATE_TILE = 8;

struct SdfInstance
{
    vec4 world_to_local[3];
    vec3 box_min;
    float scale;
    vec3 box_max;
    uint32_t sdf;
    uint32_t slot_base;
    uint32_t tint;
    uint32_t slot_count;
    uint32_t _pad;
};
static_assert(sizeof(SdfInstance) == 96, "SdfInstance must match the GPU SdfInstance");

struct SdfLevelGpu
{
    vec3 min;
    float voxel;
    vec3 max;
    float band;
    uint32_t distance_index;
    uint32_t material_index;
    uint32_t _pad[2];
};
static_assert(sizeof(SdfLevelGpu) == 48, "SdfLevelGpu must match the GPU SdfLevel");

struct SdfClipmapGpu
{
    uint32_t level_count;
    uint32_t valid_mask;
    uint32_t sampler_index;
    uint32_t resolution;
    SdfLevelGpu levels[SDF_CLIPMAP_LEVELS];
};
static_assert(sizeof(SdfClipmapGpu) == 16 + 48 * SDF_CLIPMAP_LEVELS, "SdfClipmapGpu must match the GPU SdfClipmap");

struct SkinInstance
{
    vec3 box_min;
    uint32_t joint_base;
    vec3 box_extent;
    uint32_t joint_count;
};
static_assert(sizeof(SkinInstance) == 32, "SkinInstance layout changed");
inline constexpr uint32_t SKIN_VIEW_SPLIT = 0x80000000u;

struct JointMatrices
{
    vec4 curr[3];
    vec4 prev[3];
};
static_assert(sizeof(JointMatrices) == 96, "JointMatrices layout changed");

struct Transform
{
    mat4 prev_mtx;
    mat4 curr_mtx;
};

static constexpr uint32_t TEXTURE_NONE = 0xFFFFFFFFu;
static constexpr uint32_t MATERIAL_DEFAULT = 0u;
static constexpr uint32_t MATERIAL_MODEL_MASK = 0xFu;
static constexpr uint32_t MATERIAL_ALPHA_SHIFT = 4u;
static constexpr uint32_t MATERIAL_FLAG_TWO_SIDED = 1u << 6;
static constexpr uint32_t MATERIAL_MASK_CHANNEL_SHIFT = 7u;
static constexpr uint32_t MATERIAL_ROUGHNESS_CHANNEL_SHIFT = 9u;
static constexpr uint32_t MATERIAL_METALLIC_CHANNEL_SHIFT = 11u;
static constexpr uint32_t MATERIAL_AO_CHANNEL_SHIFT = 13u;
static constexpr uint32_t MATERIAL_FLAG_UV = 1u << 15;
static constexpr uint32_t MATERIAL_FLAG_EMISSIVE = 1u << 16;

static constexpr uint32_t RASTER_BIN_OPAQUE = 0u;
static constexpr uint32_t RASTER_BIN_TWO_SIDED = 1u;
static constexpr uint32_t RASTER_BIN_MASKED = 2u;
static constexpr uint32_t RASTER_BIN_COUNT = 4u;
static constexpr uint32_t SLOT_BIN_SHIFT = 29u;
static constexpr uint32_t SLOT_MATERIAL_MASK = (1u << SLOT_BIN_SHIFT) - 1u;

static constexpr uint32_t SHADING_TILE_SIZE = 8u;
static constexpr uint32_t SHADING_TILE_SKY = 0u;
static constexpr uint32_t SHADING_TILE_LIT = 1u;
static constexpr uint32_t SHADING_TILE_MIXED = 2u;
static constexpr uint32_t SHADING_TILE_TYPES = 3u;
static constexpr uint32_t SHADING_TILES_HEADER_SIZE = SHADING_TILE_TYPES * 16u + 16u;
static constexpr uint32_t SHADING_TILES_ARGS_STRIDE = 16u;

inline uint32_t shading_tile_count(uint32_t p_width, uint32_t p_height)
{
    return ((p_width + SHADING_TILE_SIZE - 1) / SHADING_TILE_SIZE) * ((p_height + SHADING_TILE_SIZE - 1) / SHADING_TILE_SIZE);
}

struct GPUMaterial
{
    uint32_t flags;
    uint32_t mask_tex;
    float alpha_cutoff;
    uint32_t color;
    uint32_t base_tex;
    uint32_t normal_tex;
    uint32_t surface;
    uint32_t roughness_tex;
    uint32_t metallic_tex;
    uint32_t ao_tex;
    uint32_t emissive_tex;
    uint32_t emissive_color;
    float emissive_intensity;
    float normal_scale;
};
static_assert(sizeof(GPUMaterial) == 56, "GPUMaterial layout changed");

inline uint32_t material_unorm8(float p_v)
{
    return (uint32_t)(glm::clamp(p_v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

inline uint32_t material_surface(float p_roughness, float p_metallic, float p_ao_strength)
{
    return material_unorm8(p_roughness) | (material_unorm8(p_metallic) << 8) | (material_unorm8(p_ao_strength) << 16);
}

struct IndirectDispatch { uint32_t x, y, z; };

static constexpr uint32_t TERRAIN_PATCH_QUADS = 16;
static constexpr uint32_t TERRAIN_QUARTER_QUADS = 8;
static constexpr uint32_t TERRAIN_QUARTER_VERTS = (TERRAIN_QUARTER_QUADS + 1) * (TERRAIN_QUARTER_QUADS + 1);
static constexpr uint32_t TERRAIN_QUARTER_INDICES = TERRAIN_QUARTER_QUADS * TERRAIN_QUARTER_QUADS * 6;
static constexpr uint32_t TERRAIN_LEVELS = 5;
static constexpr uint32_t TERRAIN_COARSE_LEVEL = TERRAIN_LEVELS - 1;
static constexpr uint32_t TERRAIN_MAX_PATCHES = 16u * 1024;
static constexpr uint32_t TERRAIN_FINE_SLOTS = 32;
static constexpr uint32_t TERRAIN_SMALL_SLOTS = 256;
static constexpr uint32_t TERRAIN_LOD_NONE = 0xFFFFFFFFu;

struct TerrainPatch
{
    uint32_t origin_x;
    uint32_t origin_z;
    uint32_t tile;
    uint32_t packed;
};
static_assert(sizeof(TerrainPatch) == 16, "TerrainPatch layout changed");

struct TerrainTileGpu
{
    uint32_t word_base;
    uint32_t lod;
};
static_assert(sizeof(TerrainTileGpu) == 8, "TerrainTileGpu layout changed");

struct TerrainUniform
{
    vec4 origin_spacing;
    vec4 morph_camera;
    vec4 morph[TERRAIN_LEVELS];
    float height_min;
    float height_scale;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t samples_x;
    uint32_t samples_y;
    uint32_t coarse_w;
    uint32_t coarse_h;
    uint64_t heights;
    uint64_t tile_table;
    uint64_t patches;
    uint32_t coarse_base;
    uint32_t _pad;
    uint64_t bounds;
};
static_assert(sizeof(TerrainUniform) == 184, "TerrainUniform layout changed");

}
