#pragma once
#include <core/assets/guid.h>
#include <core/base/error.h>
#include <filesystem>
#include <string>
#include <vector>
#include <type_traits>
#include <cstdint>

namespace hh {

static constexpr uint32_t TERRAIN_FORMAT_VERSION = 1;
static constexpr uint32_t TERRAIN_BASE_FORMAT_VERSION = 1;
static constexpr uint32_t TERRAIN_TILE_QUADS = 256;
static constexpr uint32_t TERRAIN_APRON = 1;
static constexpr uint32_t TERRAIN_LOD_COUNT = 6;
static constexpr uint32_t TERRAIN_COARSE_STEP = 16;
static constexpr uint32_t TERRAIN_PAGE_ALIGN = 4096;
static constexpr float TERRAIN_DEFAULT_SPACING = 1.0f;
static constexpr float TERRAIN_DEFAULT_HEIGHT_MIN = 0.0f;
static constexpr float TERRAIN_DEFAULT_HEIGHT_MAX = 512.0f;

constexpr uint32_t terrain_lod_quads(uint32_t p_lod) { return TERRAIN_TILE_QUADS >> p_lod; }
constexpr uint32_t terrain_lod_samples(uint32_t p_lod) { return terrain_lod_quads(p_lod) + 1 + 2 * TERRAIN_APRON; }
constexpr uint32_t terrain_bounds_nodes()
{
    uint32_t n = 0;
    for (uint32_t l = 0; l < TERRAIN_LOD_COUNT; l++) n += (1u << l) * (1u << l);
    return n;
}

struct TerrainPayloadHeader
{
    uint32_t format_version;
    uint32_t tile_quads;
    uint32_t apron;
    uint32_t lod_count;
    uint32_t tiles_x;
    uint32_t tiles_y;
    uint32_t samples_x;
    uint32_t samples_y;
    float spacing;
    float height_min;
    float height_max;
    uint32_t layer_count;
    uint32_t coarse_step;
    uint32_t coarse_w;
    uint32_t coarse_h;
    uint32_t bounds_nodes;
    uint64_t bounds_offset;
    uint64_t bounds_size;
    uint64_t coarse_offset;
    uint64_t coarse_size;
    uint64_t directory_offset;
    uint64_t directory_size;
};
static_assert(sizeof(TerrainPayloadHeader) == 112, "TerrainPayloadHeader layout changed");
static_assert(std::is_trivially_copyable_v<TerrainPayloadHeader>, "must be blittable");

struct TerrainTileEntry
{
    uint64_t offset;
    uint32_t height_size;
    uint32_t weights_size;
    uint32_t holes_size;
    uint32_t _pad;
};
static_assert(sizeof(TerrainTileEntry) == 24, "TerrainTileEntry layout changed");
static_assert(std::is_trivially_copyable_v<TerrainTileEntry>, "must be blittable");

struct TerrainBaseHeader
{
    uint32_t format_version;
    uint32_t width;
    uint32_t height;
    uint32_t bits;
};
static_assert(sizeof(TerrainBaseHeader) == 16, "TerrainBaseHeader layout changed");
static_assert(std::is_trivially_copyable_v<TerrainBaseHeader>, "must be blittable");

struct TerrainBase
{
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t bits = 16;
    std::vector<uint16_t> samples;

    bool valid() const { return width >= 2 && height >= 2 && samples.size() == (size_t)width * height; }
    Error load(const std::filesystem::path& p_path);
    Error save(const std::filesystem::path& p_path, Guid p_owner) const;
};

}
