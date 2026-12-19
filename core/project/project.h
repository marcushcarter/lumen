#pragma once
#include <core/project/project_settings.h>
#include <core/base/error.h>
#include <core/assets/guid.h>
#include <filesystem>
#include <string>
#include <string_view>

namespace hh {

struct Project
{
    /***************/
    /**** FILES ****/
    /***************/

    static constexpr uint32_t FORMAT_VERSION = 1;

    static constexpr const char* FILE_NAME = "Data/project.config";
    static constexpr const char* FILE_ASSETDB = "Data/assetdb.bin";
    static constexpr const char* FILE_ICON = "Data/Content/icon.ico";
    static constexpr const char* FILE_SPLASH = "Data/Content/splash.png";
    static constexpr const char* FILE_PLAY_SCENE = "Data/Editor/play_scene.scene";

    static constexpr const char* DIR_DATA = "Data";
    static constexpr const char* DIR_ASSETS = "Data/Assets";
    static constexpr const char* DIR_CONTENT = "Data/Content";
    static constexpr const char* DIR_EDITOR = "Data/Editor";
    static constexpr const char* SOURCE_EXTENSION = ".src.bin";

    std::filesystem::path root;
    std::filesystem::path data_dir;
    std::filesystem::path assets_dir;
    std::filesystem::path content_dir;
    std::filesystem::path editor_dir;

    void _resolve_dirs(const std::filesystem::path& p_root);
    static Error _ensure_layout(const std::filesystem::path& p_root);
    std::filesystem::path content_path(Guid p_guid) const;
    std::filesystem::path content_path(Guid p_guid, const char* p_extension) const;
    std::filesystem::path source_path(Guid p_guid) const { return content_path(p_guid, SOURCE_EXTENSION); }
    static bool is_source(const std::filesystem::path& p_path);
    void remove_content(Guid p_guid) const;
    std::filesystem::path icon_path() const { return root / FILE_ICON; }
    std::filesystem::path splash_path() const { return root / FILE_SPLASH; }

    /***************/
    /**** STATE ****/
    /***************/

    std::string name;
    ProjectSettings settings;

    Error load(const std::filesystem::path& p_root, bool p_authoring);
    Error save() const;
    void unload();
    bool loaded() const { return !root.empty(); }
    const std::string& window_title() const { return settings.window_title.empty() ? name : settings.window_title; }
    std::string default_export_name() const { return name + "_export"; }
    std::string export_folder() const { return settings.export_folder.empty() ? default_export_name() : settings.export_folder; }
    std::string export_exe() const;

    static Error create(const std::filesystem::path& p_root, std::string_view p_name);
    static Error destroy(const std::filesystem::path& p_root);
    static std::string peek_name(const std::filesystem::path& p_root);

    /*********************/
    /**** ASSET PATHS ****/
    /*********************/

    static constexpr const char* ASSET_PATH_ROOT = "Assets";

    static std::string asset_path_from(const std::filesystem::path& p_assets_dir, const std::filesystem::path& p_path);
    static std::filesystem::path asset_path_resolve_from(const std::filesystem::path& p_assets_dir, std::string_view p_asset_path);
    std::string asset_path(const std::filesystem::path& p_path) const { return asset_path_from(assets_dir, p_path); }
    std::filesystem::path asset_path_resolve(std::string_view p_asset_path) const { return asset_path_resolve_from(assets_dir, p_asset_path); }
};

}
