#pragma once
#include <cstdint>
#include <IconsFontAwesome6.h>

namespace lumen {

enum class DebugViewOp : uint32_t {
    COPY = 0,
    CLUSTERS,
    OVERDRAW,
    WORLD_NORMAL,
    UV_CHECKER,
    CLUSTER_STREAMING,
    TRIANGLES,
    TERRAIN_STREAMING,
    TERRAIN_LOD,
    BASE_COLOR,
    DEPTH,
    WATER_CONTEXT,
    DEPTH_NORMAL,
    VELOCITY,
    GI_RADIANCE,
    GI_HISTORY,
    AO,
    ROUGHNESS,
    METALLIC,
};

enum class DebugViewInputs : uint32_t {
    NONE = 0,
    SOURCE = 1u << 0,
    VISBUF = 1u << 1,
    DEPTH = 1u << 2,
    GEOMETRY = 1u << 3,
    TERRAIN = 1u << 4,
    LIT = 1u << 5,
    SDF = 1u << 6,
    SDF_ALBEDO = 1u << 7,
    SDF_GBUFFER = 1u << 8,
    SURFELS = 1u << 9,
    SURFEL_IRRADIANCE = 1u << 10,
    SURFEL_SAMPLES = 1u << 11,
    SURFEL_BLENDED = 1u << 12,
    SURFEL_RTGI_RAYS = 1u << 13,
    SURFEL_RTGI_SAMPLES = 1u << 14,
    SURFEL_RAY_BUDGET = 1u << 15,
    SURFEL_NOISE = 1u << 16,
    SDF_RAYMARCH = 1u << 17,
};

constexpr DebugViewInputs operator|(DebugViewInputs a, DebugViewInputs b) { return (DebugViewInputs)((uint32_t)a | (uint32_t)b); }
constexpr bool operator&(DebugViewInputs a, DebugViewInputs b) { return ((uint32_t)a & (uint32_t)b) != 0; }

struct DebugViewCategory
{
    const char* icon;
    const char* name;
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
};

static constexpr DebugViewCategory DV_CAT_CLUSTERS = { ICON_FA_CUBES, "Cluster Visualization" };
static constexpr DebugViewCategory DV_CAT_GEOMETRY = { ICON_FA_SHAPES, "Geometry Inspection" };
static constexpr DebugViewCategory DV_CAT_TERRAIN = { ICON_FA_MOUNTAIN, "Terrain" };
static constexpr DebugViewCategory DV_CAT_BUFFERS = { ICON_FA_LAYER_GROUP, "Buffer Visualization" };
static constexpr DebugViewCategory DV_CAT_LIGHTING = { ICON_FA_SUN, "Lighting" };
static constexpr DebugViewCategory DV_CAT_GI = { ICON_FA_LIGHTBULB, "Global Illumination" };
static constexpr DebugViewCategory DV_CAT_REFLECTIONS = { ICON_FA_MOON, "Reflections" };
static constexpr DebugViewCategory DV_CAT_SDF = { ICON_FA_CUBE, "SDF" };
static constexpr DebugViewCategory DV_CAT_WATER = { ICON_FA_WATER, "Water" };

static constexpr DebugView DEBUG_VIEWS[] = {
    { ICON_FA_EYE, "Lit", nullptr, "DisplayColor", DebugViewOp::COPY, DebugViewInputs::SOURCE },

    { nullptr, "Base Color", &DV_CAT_BUFFERS, "G_Albedo", DebugViewOp::BASE_COLOR, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Roughness", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::ROUGHNESS, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Metallic", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::METALLIC, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Scene Normal", &DV_CAT_BUFFERS, "G_Normal", DebugViewOp::WORLD_NORMAL, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Depth", &DV_CAT_BUFFERS, nullptr, DebugViewOp::DEPTH, DebugViewInputs::DEPTH },
    { nullptr, "Velocity", &DV_CAT_BUFFERS, "G_Motion", DebugViewOp::VELOCITY, DebugViewInputs::SOURCE },

    { nullptr, nullptr, &DV_CAT_LIGHTING, nullptr, DebugViewOp::COPY, DebugViewInputs::NONE, 0, true },

    { nullptr, "Ambient Occlusion", &DV_CAT_GI, "SS_AoHistory", DebugViewOp::AO, DebugViewInputs::SOURCE | DebugViewInputs::LIT },
    { nullptr, "Surfels", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFELS },
    { nullptr, "Surfel Irradiance", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_IRRADIANCE },
    { nullptr, "Surfel GI Blended", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_BLENDED },
    { nullptr, "Surfel Samples", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_SAMPLES },
    { nullptr, "Surfel Ray Budget", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_RAY_BUDGET },
    { nullptr, "Surfel Noise", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_NOISE },
    { nullptr, "RTGI Rays", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_RTGI_RAYS },
    { nullptr, "RTGI Samples", &DV_CAT_GI, "Surfel_Debug", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::SURFEL_RTGI_SAMPLES },

    { nullptr, "SSR Samples", &DV_CAT_REFLECTIONS, "SS_RfSample", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT },
    { nullptr, "SSR Filtered", &DV_CAT_REFLECTIONS, "SS_RfFinal", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT },
    { nullptr, "SSR History Length", &DV_CAT_REFLECTIONS, "SS_RfHistory", DebugViewOp::GI_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT },

    { nullptr, "SDF Traced (2 Bounces)", &DV_CAT_SDF, "SDF_Reference", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::SDF, 0, true },
    { nullptr, "SDF Albedo", &DV_CAT_SDF, "SDF_Reference", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::SDF_ALBEDO, 0, true },
    { nullptr, "SDF GI (G-Buffer Primary)", &DV_CAT_SDF, "SDF_Reference", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::SDF_GBUFFER, 0, true },

    { nullptr, "UV Checker", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::UV_CHECKER, DebugViewInputs::VISBUF | DebugViewInputs::GEOMETRY | DebugViewInputs::TERRAIN },
    { nullptr, "Triangles", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TRIANGLES, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Depth Normal", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::DEPTH_NORMAL, DebugViewInputs::DEPTH },
    { nullptr, "Global SDF", &DV_CAT_GEOMETRY, "SDF_View", DebugViewOp::COPY, DebugViewInputs::SOURCE | DebugViewInputs::SDF_RAYMARCH },

    { nullptr, "Clusters", &DV_CAT_CLUSTERS, nullptr, DebugViewOp::CLUSTERS, DebugViewInputs::VISBUF },
    { nullptr, "Cluster Streaming", &DV_CAT_CLUSTERS, nullptr, DebugViewOp::CLUSTER_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::GEOMETRY },
    { nullptr, "Overdraw", &DV_CAT_CLUSTERS, nullptr, DebugViewOp::OVERDRAW, DebugViewInputs::DEPTH },

    { nullptr, "Terrain Streaming", &DV_CAT_TERRAIN, nullptr, DebugViewOp::TERRAIN_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Terrain LOD", &DV_CAT_TERRAIN, nullptr, DebugViewOp::TERRAIN_LOD, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },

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
