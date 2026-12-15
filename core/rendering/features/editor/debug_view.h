#pragma once
#include <cstdint>
#include <IconsFontAwesome6.h>

namespace lumen {

enum class DebugViewOp : uint32_t {
    COPY = 0,
    CLUSTERS = 1,
    OVERDRAW = 2,
    WORLD_NORMAL = 3,
    CLUSTER_STREAMING = 5,
    TRIANGLES = 6,
    TERRAIN_STREAMING = 7,
    TERRAIN_LOD = 8,
    BASE_COLOR = 9,
    DEPTH = 10,
    WATER_CONTEXT = 11,
    VELOCITY = 13,
    GI_RADIANCE = 14,
    GI_HISTORY = 15,
    AO = 16,
    ROUGHNESS = 17,
    METALLIC = 18,
    PROXY_TRACE = 19,
    PROXY_LIT = 20,
    PROXY_LIT_ACCUM = 21,
    SUN_SHADOW = 22,
    SHADOW_CASCADES = 23,
    SDF_TRACE = 24,
    SDF_LIT = 25,
    SDF_LIT_ACCUM = 26,
    CONTACT_SHADOW = 27,
    CLOUD_COLOR = 28,
    CLOUD_TRANSMITTANCE = 29,
    CLOUD_DEPTH = 30,
    CLOUD_SHADOW = 31,
    CLOUD_COVERAGE = 32,
    FOG_SCATTERING = 33,
    FOG_TRANSMITTANCE = 34,
    TAA_HISTORY = 35,
};

enum class DebugViewInputs : uint32_t {
    NONE = 0,
    SOURCE = 1u << 0,
    VISBUF = 1u << 1,
    DEPTH = 1u << 2,
    GEOMETRY = 1u << 3,
    TERRAIN = 1u << 4,
    LIT = 1u << 5,
    TRACE = 1u << 6,
    GBUFFER = 1u << 7,
    GI_CACHE_CELLS = 1u << 9,
    GI_CACHE_IRRADIANCE = 1u << 10,
    GI_CACHE_SAMPLES = 1u << 11,
    GI_CACHE_FRAME_SAMPLES = 1u << 12,
    SHADOWS = 1u << 13,
    SDF = 1u << 14,
    REFLECTION_PATH = 1u << 15,
    VOLUMETRICS = 1u << 16,
};

constexpr DebugViewInputs operator|(DebugViewInputs a, DebugViewInputs b) { return (DebugViewInputs)((uint32_t)a | (uint32_t)b); }
constexpr bool operator&(DebugViewInputs a, DebugViewInputs b) { return ((uint32_t)a & (uint32_t)b) != 0; }

struct DebugViewCategory
{
    const char* icon;
    const char* name;
    const DebugViewCategory* parent = nullptr;

    const DebugViewCategory* root() const { return parent ? parent : this; }
};

struct DebugView
{
    const char* icon;
    const char* name;
    const DebugViewCategory* category;
    const char* image;
    DebugViewOp op;
    DebugViewInputs inputs;
    uint32_t water = 0;
    bool hidden = false;
    bool dev = false;
};

static constexpr DebugViewCategory DV_CAT_GEOMETRY = { ICON_FA_SHAPES, "Geometry" };
static constexpr DebugViewCategory DV_CAT_BUFFERS = { ICON_FA_LAYER_GROUP, "Buffer Visualization" };
static constexpr DebugViewCategory DV_CAT_LIGHTING = { ICON_FA_SUN, "Lighting" };
static constexpr DebugViewCategory DV_CAT_SHADOWS = { ICON_FA_SUN, "Shadows", &DV_CAT_LIGHTING };
static constexpr DebugViewCategory DV_CAT_GI = { ICON_FA_LIGHTBULB, "Global Illumination", &DV_CAT_LIGHTING };
static constexpr DebugViewCategory DV_CAT_REFLECTIONS = { ICON_FA_MOON, "Reflections", &DV_CAT_LIGHTING };
static constexpr DebugViewCategory DV_CAT_VOLUMETRICS = { ICON_FA_CLOUD, "Volumetrics" };
static constexpr DebugViewCategory DV_CAT_CLOUDS = { ICON_FA_CLOUD, "Clouds", &DV_CAT_VOLUMETRICS };
static constexpr DebugViewCategory DV_CAT_FOG = { ICON_FA_CLOUD, "Fog", &DV_CAT_VOLUMETRICS };
static constexpr DebugViewCategory DV_CAT_WATER = { ICON_FA_WATER, "Water" };
static constexpr DebugViewCategory DV_CAT_TRACE = { ICON_FA_ROUTE, "Trace" };

static constexpr DebugView DEBUG_VIEWS[] = {
    { ICON_FA_EYE, "Lit", nullptr, "DisplayColor", DebugViewOp::COPY, DebugViewInputs::SOURCE },
    { ICON_FA_CUBE, "Dev", nullptr, "DisplayColor", DebugViewOp::COPY, DebugViewInputs::SOURCE, 0, false, true },

    { nullptr, "Base Color", &DV_CAT_BUFFERS, "G_Albedo", DebugViewOp::BASE_COLOR, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Roughness", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::ROUGHNESS, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Metallic", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::METALLIC, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Scene Normal", &DV_CAT_BUFFERS, "G_Normal", DebugViewOp::WORLD_NORMAL, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Depth", &DV_CAT_BUFFERS, nullptr, DebugViewOp::DEPTH, DebugViewInputs::DEPTH },
    { nullptr, "Velocity", &DV_CAT_BUFFERS, "G_Motion", DebugViewOp::VELOCITY, DebugViewInputs::SOURCE },
    { nullptr, "Disocclusion", &DV_CAT_BUFFERS, "UpscaledColor", DebugViewOp::TAA_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT },

    { nullptr, "Sun Shadow", &DV_CAT_SHADOWS, nullptr, DebugViewOp::SUN_SHADOW, DebugViewInputs::SHADOWS | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER },
    { nullptr, "Contact Shadow", &DV_CAT_SHADOWS, nullptr, DebugViewOp::CONTACT_SHADOW, DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER },
    { nullptr, "Shadow Cascades", &DV_CAT_SHADOWS, nullptr, DebugViewOp::SHADOW_CASCADES, DebugViewInputs::SHADOWS | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER },

    { nullptr, "Ambient Occlusion", &DV_CAT_GI, "SS_AoHistory", DebugViewOp::AO, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI Samples", &DV_CAT_GI, "GI_Raw", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI Tile Fit", &DV_CAT_GI, "GI_Gather", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI Temporal", &DV_CAT_GI, "GI_History", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI Filtered", &DV_CAT_GI, "Diffuse_GI", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI History Length", &DV_CAT_GI, "GI_History", DebugViewOp::GI_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "GI Cache Cells", &DV_CAT_GI, "GiCache_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::GI_CACHE_CELLS, 0, true },
    { nullptr, "GI Cache Irradiance", &DV_CAT_GI, "GiCache_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::GI_CACHE_IRRADIANCE, 0, true },
    { nullptr, "GI Cache Samples", &DV_CAT_GI, "GiCache_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::GI_CACHE_SAMPLES, 0, true },
    { nullptr, "GI Cache Frame Samples", &DV_CAT_GI, "GiCache_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::GI_CACHE_FRAME_SAMPLES, 0, true },

    { nullptr, "Reflection Path", &DV_CAT_REFLECTIONS, "SS_RfSample", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::REFLECTION_PATH, 0, true },
    { nullptr, "SSR Samples", &DV_CAT_REFLECTIONS, "SS_RfSample", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "SSR Resolved", &DV_CAT_REFLECTIONS, "SS_RfResolved", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "SSR Final", &DV_CAT_REFLECTIONS, "SS_RfFinal", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },
    { nullptr, "SSR History Length", &DV_CAT_REFLECTIONS, "SS_RfHistory", DebugViewOp::GI_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT, 0, true },

    { nullptr, "Cloud Color", &DV_CAT_CLOUDS, nullptr, DebugViewOp::CLOUD_COLOR, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Cloud Transmittance", &DV_CAT_CLOUDS, nullptr, DebugViewOp::CLOUD_TRANSMITTANCE, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Cloud Depth", &DV_CAT_CLOUDS, nullptr, DebugViewOp::CLOUD_DEPTH, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Cloud Shadow", &DV_CAT_CLOUDS, nullptr, DebugViewOp::CLOUD_SHADOW, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Cloud Coverage Map", &DV_CAT_CLOUDS, nullptr, DebugViewOp::CLOUD_COVERAGE, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Fog Scattering", &DV_CAT_FOG, nullptr, DebugViewOp::FOG_SCATTERING, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Fog Transmittance", &DV_CAT_FOG, nullptr, DebugViewOp::FOG_TRANSMITTANCE, DebugViewInputs::VOLUMETRICS | DebugViewInputs::LIT | DebugViewInputs::DEPTH, 0, true },

    { nullptr, "Triangles", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TRIANGLES, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Clusters", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::CLUSTERS, DebugViewInputs::VISBUF },
    { nullptr, "Cluster Streaming", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::CLUSTER_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::GEOMETRY },
    { nullptr, "Terrain Streaming", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TERRAIN_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Terrain LOD", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TERRAIN_LOD, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Overdraw", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::OVERDRAW, DebugViewInputs::DEPTH },

    { nullptr, "Proxy BVH", &DV_CAT_TRACE, nullptr, DebugViewOp::PROXY_TRACE, DebugViewInputs::TRACE | DebugViewInputs::TERRAIN, 0, true },
    { nullptr, "Proxy Lit", &DV_CAT_TRACE, nullptr, DebugViewOp::PROXY_LIT, DebugViewInputs::TRACE | DebugViewInputs::TERRAIN | DebugViewInputs::GBUFFER | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "Proxy Lit Accumulated", &DV_CAT_TRACE, nullptr, DebugViewOp::PROXY_LIT_ACCUM, DebugViewInputs::TRACE | DebugViewInputs::TERRAIN | DebugViewInputs::GBUFFER | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "SDF", &DV_CAT_TRACE, nullptr, DebugViewOp::SDF_TRACE, DebugViewInputs::SDF | DebugViewInputs::TERRAIN, 0, true },
    { nullptr, "SDF Lit", &DV_CAT_TRACE, nullptr, DebugViewOp::SDF_LIT, DebugViewInputs::SDF | DebugViewInputs::TERRAIN | DebugViewInputs::GBUFFER | DebugViewInputs::DEPTH, 0, true },
    { nullptr, "SDF Lit Accumulated", &DV_CAT_TRACE, nullptr, DebugViewOp::SDF_LIT_ACCUM, DebugViewInputs::SDF | DebugViewInputs::TERRAIN | DebugViewInputs::GBUFFER | DebugViewInputs::DEPTH, 0, true },

    { nullptr, "Caustics", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 1 },
    { nullptr, "Depth", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 2 },
    { nullptr, "Speed", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 3 },
    { nullptr, "Foam", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 4 },
    { nullptr, "Vorticity", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 5 },
    { nullptr, "Fresnel", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 6 },
    { nullptr, "View Thickness", &DV_CAT_WATER, nullptr, DebugViewOp::WATER_CONTEXT, DebugViewInputs::DEPTH | DebugViewInputs::LIT, 7 },
};
static constexpr int DEBUG_VIEW_COUNT = (int)(sizeof(DEBUG_VIEWS) / sizeof(DEBUG_VIEWS[0]));

}
