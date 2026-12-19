#pragma once
#include <editor/assets/import/asset_import_tracker.h>
#include <core/assets/terrain.h>
#include <core/scene/scene_settings.h>
#include <filesystem>
#include <vector>

namespace hh {

struct EditorContext;
struct Project;

struct TerrainCooker
{
    static constexpr float LOAD_SHARE = 0.1f;
    static constexpr float TILES_END = 0.95f;
    static constexpr uint32_t MAX_SIZE = 64u * TERRAIN_TILE_QUADS + 1u;

    struct Job {
        std::filesystem::path image;
        std::filesystem::path base;
        std::filesystem::path staged_base;
        std::filesystem::path staged_bin;
        Guid scene;
        TerrainSettings settings;
        ImportStep step;
        bool flat = false;
    };

    static Error write_cooked(const std::filesystem::path& p_bin, Guid p_guid, const uint16_t* p_samples, uint32_t p_w, uint32_t p_h, float p_spacing, float p_height_min, float p_height_max, const ImportStep* p_step, uint32_t& r_tiles_x, uint32_t& r_tiles_y);
    static void flat_base(const TerrainSettings& p_settings, TerrainBase& r_base);
    static void evaluate(const TerrainBase& p_base, std::vector<uint16_t>& r_heights);
    static bool import_heightmap(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const std::filesystem::path& p_image, const TerrainSettings& p_settings);
    static bool generate(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const TerrainSettings& p_settings);
    static Error migrate_legacy(const Project& p_project, Guid p_legacy, Guid p_scene, TerrainSettings& r_settings);

    static Error _load_image(const std::filesystem::path& p_image, TerrainBase& r_base);
    static Error _cook(const Job& p_job);
    static bool _start(EditorContext& ctx, Guid p_scene, const std::filesystem::path& p_scene_path, const std::filesystem::path& p_image, const TerrainSettings& p_settings);
};

}
