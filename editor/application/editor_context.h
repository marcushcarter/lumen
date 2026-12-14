#pragma once
#include <functional>
#include <filesystem>
#include <vector>
#include <drivers/windows/window_driver_win32.h>
#include <core/assets/guid.h>

namespace lumen {

namespace drivers { struct ImGuiDriver; }
namespace drivers { struct GitDriver; }
struct Renderer;
struct Project;
struct Scene;
struct EditorPlay;
struct ProjectManager;
struct SceneDocument;
struct TemplateDocument;
struct DocumentManager;
struct EditorSelection;
struct EditorRenderPath;
struct ProfilingSettings;
struct EditorSettings;
struct EditorResources;
struct AssetImportTracker;
struct AssetRegistry;
struct TextureViewer;
struct ImportDialog;
struct ReferencesDialog;
struct ThumbnailCache;
struct OrbitCamera;
struct FrameStats;
struct ResourceViewerPanel;
enum class AssetType : uint32_t;

struct EditorContext
{
    drivers::WindowDriverWin32* win32 = nullptr;
    drivers::WindowDriverWin32::Window* main_window = nullptr;
    drivers::ImGuiDriver* imgui = nullptr;
    drivers::GitDriver* git = nullptr;

    Renderer* renderer = nullptr;
    Project* project = nullptr;
    Scene* scene = nullptr;
    Scene* main_scene = nullptr;

    ProjectManager* project_manager = nullptr;
    SceneDocument* scene_document = nullptr;
    TemplateDocument* template_doc = nullptr;
    DocumentManager* documents = nullptr;
    EditorSelection* selection = nullptr;
    EditorSelection* main_selection = nullptr;
    OrbitCamera* editor_camera = nullptr;
    const FrameStats* frame_stats = nullptr;

    EditorRenderPath* render_path = nullptr;
    EditorSettings* settings = nullptr;
    ProfilingSettings* profiling = nullptr;
    EditorResources* resources = nullptr;
    AssetImportTracker* imports = nullptr;
    AssetRegistry* assets = nullptr;
    TextureViewer* texture_viewer = nullptr;
    ImportDialog* import_dialog = nullptr;
    ReferencesDialog* references_dialog = nullptr;
    ThumbnailCache* thumbnails = nullptr;
    ResourceViewerPanel* resource_viewer = nullptr;

    std::function<void(const std::filesystem::path&)> open_project_callback;
    std::function<void()> close_project_callback;
    std::function<void()> save_all_callback;
    std::function<void(const std::vector<std::filesystem::path>&)> reload_asset_documents;
    std::function<bool(AssetType, Guid, const std::filesystem::path&)> view_asset;
    std::function<void(std::function<void()>)> reload_project_callback;

    std::function<bool(const std::filesystem::path&)> run_is_running;
    std::function<void(const std::filesystem::path&)> run_toggle;

    EditorPlay* play = nullptr;
    std::function<bool()> pie_is_playing;
    std::function<void()> pie_toggle_play;
    std::function<void()> water_bake;
    std::function<bool()> pie_is_paused;
    std::function<void()> pie_toggle_pause;
    std::function<void()> pie_step;
    std::function<bool()> pie_is_scaled;
    std::function<void()> pie_toggle_scaled;
};

}
