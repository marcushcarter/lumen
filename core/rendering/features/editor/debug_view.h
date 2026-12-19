#pragma once
#include <cstdint>
#include <IconsFontAwesome6.h>

namespace hh {

enum class DebugViewOp : uint32_t {
    COPY = 0,
    MESHLETS = 1,
    OVERDRAW = 2,
    WORLD_NORMAL = 3,
    MESH_LOD = 4,
    MESHLET_STREAMING = 5,
    TRIANGLES = 6,
    TERRAIN_STREAMING = 7,
    TERRAIN_LOD = 8,
    BASE_COLOR = 9,
    DEPTH = 10,
    VELOCITY = 13,
    GI_RADIANCE = 14,
    GI_HISTORY = 15,
    ROUGHNESS = 17,
    METALLIC = 18,
    SUN_SHADOW = 22,
    SHADOW_CASCADES = 23,
    CONTACT_SHADOW = 27,
    TAA_HISTORY = 35,
    WORLD_REPRESENTATION = 36,
    SDF_STEPS = 37,
    GI_VISIBILITY = 38,
    GI_SOURCE = 39,
    RADIANCE_CACHE = 40,
    RADIANCE_CACHE_CELLS = 41,
    GI_SH = 42,
    GI_SH_HISTORY = 43,
};

enum class DebugViewInputs : uint32_t {
    NONE = 0,
    SOURCE = 1u << 0,
    VISBUF = 1u << 1,
    DEPTH = 1u << 2,
    GEOMETRY = 1u << 3,
    TERRAIN = 1u << 4,
    LIT = 1u << 5,
    GBUFFER = 1u << 7,
    SHADOWS = 1u << 13,
    SDF = 1u << 14,
    CACHE = 1u << 15,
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
    bool hidden = false;
    bool dev = false;
};

static constexpr DebugViewCategory DV_CAT_GEOMETRY = { ICON_FA_SHAPES, "Geometry" };
static constexpr DebugViewCategory DV_CAT_BUFFERS = { ICON_FA_LAYER_GROUP, "Buffer Visualization" };
static constexpr DebugViewCategory DV_CAT_LIGHTING = { ICON_FA_SUN, "Lighting" };
static constexpr DebugViewCategory DV_CAT_SHADOWS = { ICON_FA_SUN, "Shadows", &DV_CAT_LIGHTING };
static constexpr DebugViewCategory DV_CAT_GI = { ICON_FA_LIGHTBULB, "Global Illumination", &DV_CAT_LIGHTING };
static constexpr DebugViewCategory DV_CAT_REFLECTIONS = { ICON_FA_MOON, "Reflections", &DV_CAT_LIGHTING };

static constexpr DebugView DEBUG_VIEWS[] = {
    { ICON_FA_EYE, "Lit", nullptr, "DisplayColor", DebugViewOp::COPY, DebugViewInputs::SOURCE },
    { ICON_FA_CUBE, "Dev", nullptr, "DisplayColor", DebugViewOp::COPY, DebugViewInputs::SOURCE, false, true },

    { nullptr, "Base Color", &DV_CAT_BUFFERS, "G_Albedo", DebugViewOp::BASE_COLOR, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Roughness", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::ROUGHNESS, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH , true },
    { nullptr, "Metallic", &DV_CAT_BUFFERS, "G_Surface", DebugViewOp::METALLIC, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH , true },
    { nullptr, "Scene Normal", &DV_CAT_BUFFERS, "G_Normal", DebugViewOp::WORLD_NORMAL, DebugViewInputs::SOURCE | DebugViewInputs::DEPTH },
    { nullptr, "Depth", &DV_CAT_BUFFERS, nullptr, DebugViewOp::DEPTH, DebugViewInputs::DEPTH },
    { nullptr, "Velocity", &DV_CAT_BUFFERS, "G_Motion", DebugViewOp::VELOCITY, DebugViewInputs::SOURCE },
    { nullptr, "Disocclusion", &DV_CAT_BUFFERS, "UpscaledColor", DebugViewOp::TAA_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT },

    { nullptr, "Sun Shadow", &DV_CAT_SHADOWS, nullptr, DebugViewOp::SUN_SHADOW, DebugViewInputs::SHADOWS | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Contact Shadow", &DV_CAT_SHADOWS, nullptr, DebugViewOp::CONTACT_SHADOW, DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Shadow Cascades", &DV_CAT_SHADOWS, nullptr, DebugViewOp::SHADOW_CASCADES, DebugViewInputs::SHADOWS | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },

    { nullptr, "Diffuse GI Samples", &DV_CAT_GI, "GI_DiffuseSample", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Diffuse GI ReSTIR", &DV_CAT_GI, "GI_DiffuseRestir", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Diffuse GI Resolve", &DV_CAT_GI, "GI_DiffuseCurrent", DebugViewOp::GI_SH, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Diffuse GI Temporal Filter", &DV_CAT_GI, "GI_DiffuseHistory", DebugViewOp::GI_SH, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Diffuse GI Spatial Filter", &DV_CAT_GI, "GI_Diffuse", DebugViewOp::GI_SH, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Diffuse GI Near", &DV_CAT_GI, "GI_DiffuseNear", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Diffuse GI Near Visibility", &DV_CAT_GI, "GI_DiffuseNear", DebugViewOp::GI_VISIBILITY, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Diffuse GI Far Source", &DV_CAT_GI, "GI_DiffuseSample", DebugViewOp::GI_SOURCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Diffuse GI History Length", &DV_CAT_GI, "GI_DiffuseHistory", DebugViewOp::GI_SH_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Radiance Cache", &DV_CAT_GI, nullptr, DebugViewOp::RADIANCE_CACHE, DebugViewInputs::CACHE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },
    { nullptr, "Radiance Cache Cells", &DV_CAT_GI, nullptr, DebugViewOp::RADIANCE_CACHE_CELLS, DebugViewInputs::CACHE | DebugViewInputs::LIT | DebugViewInputs::DEPTH | DebugViewInputs::GBUFFER , true },

    { nullptr, "Specular GI Samples", &DV_CAT_REFLECTIONS, "GI_SpecularSample", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Specular GI Temporal Filter", &DV_CAT_REFLECTIONS, "GI_SpecularHistory", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Specular GI Spatial Blur", &DV_CAT_REFLECTIONS, "GI_Specular", DebugViewOp::GI_RADIANCE, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },
    { nullptr, "Specular GI History Length", &DV_CAT_REFLECTIONS, "GI_SpecularHistory", DebugViewOp::GI_HISTORY, DebugViewInputs::SOURCE | DebugViewInputs::LIT , true },

    { nullptr, "Triangles", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TRIANGLES, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN },
    { nullptr, "Meshlets", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::MESHLETS, DebugViewInputs::VISBUF },
    { nullptr, "Mesh LOD", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::MESH_LOD, DebugViewInputs::VISBUF | DebugViewInputs::GEOMETRY },
    { nullptr, "Meshlet Streaming", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::MESHLET_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::GEOMETRY },
    { nullptr, "Terrain Streaming", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TERRAIN_STREAMING, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN , true },
    { nullptr, "Terrain LOD", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::TERRAIN_LOD, DebugViewInputs::VISBUF | DebugViewInputs::TERRAIN , true },
    { nullptr, "Overdraw", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::OVERDRAW, DebugViewInputs::DEPTH },
    { nullptr, "World SDF", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::WORLD_REPRESENTATION, DebugViewInputs::SDF | DebugViewInputs::TERRAIN , true },
    { nullptr, "World SDF Steps", &DV_CAT_GEOMETRY, nullptr, DebugViewOp::SDF_STEPS, DebugViewInputs::SDF , true },
};
static constexpr int DEBUG_VIEW_COUNT = (int)(sizeof(DEBUG_VIEWS) / sizeof(DEBUG_VIEWS[0]));

}
