#pragma once
#include <core/assets/guid.h>
#include <editor/assets/texture_viewer.h>
#include <editor/layout/panel.h>
#include <editor/viewport/orbit_camera.h>
#include <editor/viewport/preview_view.h>
#include <IconsFontAwesome6.h>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lumen {

struct LTexture;
struct ToolbarRow;
struct AssetDocument;
struct AnimationDocument;

enum class ViewerKind : uint8_t { NONE, TEXTURE, ANIMATION, MESH, MATERIAL };

struct ResourceViewerPanel : Panel
{
    static constexpr float MIN_ZOOM = 1.0f / 64.0f;
    static constexpr float MAX_ZOOM = 64.0f;
    static constexpr float ZOOM_STEP = 1.2f;
    static constexpr float CHECKER_SIZE = 12.0f;
    static constexpr float SCRUB_MIN_W = 60.0f;
    static constexpr float MESH_FIELD_EMS = 12.0f;

    struct View { VkImageView view = VK_NULL_HANDLE; uint8_t mask = 0; };

    ViewerKind kind = ViewerKind::NONE;
    Guid guid;
    std::filesystem::path path;
    std::string _title;
    std::string _source;
    uint64_t _disk_size = 0;

    uint8_t channels = TextureViewer::CHANNEL_ALL;
    bool normal_view = false;
    float zoom = 1.0f;
    ImVec2 pan = ImVec2(0.0f, 0.0f);
    bool _fit_pending = true;
    VkImage _image = VK_NULL_HANDLE;
    std::vector<View> _views;

    std::unique_ptr<AssetDocument> document;
    PreviewView preview;
    bool inspecting = false;
    uint32_t mesh_view = 0;
    uint64_t _seen_selection = 0;
    bool scrubbing = false;
    bool was_playing = false;

    ResourceViewerPanel();
    ~ResourceViewerPanel() override;

    const char* name() const override { return "Resource Viewer"; }
    const char* icon() const override { return ICON_FA_IMAGE; }
    bool closable() const override { return true; }
    ImVec2 window_padding() const override { return ImVec2(0.0f, 0.0f); }
    ImGuiWindowFlags window_flags() const override { return ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse; }

    bool _close_current(EditorContext& ctx);
    bool close(EditorContext& ctx);
    bool open_texture(EditorContext& ctx, Guid p_guid, const std::filesystem::path& p_path);
    bool open_document(EditorContext& ctx, ViewerKind p_kind, Guid p_guid, const std::filesystem::path& p_path);
    void release(EditorContext& ctx);
    void reload(EditorContext& ctx);
    AnimationDocument* animation() const;
    void inspect(EditorContext& ctx);
    void sync_inspect(EditorContext& ctx);
    bool dirty() const;
    Error save(EditorContext& ctx);
    void draw_properties(EditorContext& ctx);
    void _draw_texture_info(EditorContext& ctx);

    const LTexture* texture(EditorContext& ctx) const;
    uint8_t visible_channels(EditorContext& ctx) const;
    void _draw_texture_canvas(EditorContext& ctx, ImVec2 p_min, ImVec2 p_max);
    void _draw_texture_toolbar(EditorContext& ctx);
    VkImageView _view(EditorContext& ctx, const drivers::DeviceDriverVulkan::Image& p_image);
    void _release_views(EditorContext& ctx);

    void _draw_document_canvas(EditorContext& ctx, ImVec2 p_min, ImVec2 p_max);
    void _draw_document_toolbar(EditorContext& ctx);
    void _draw_animation_controls(ToolbarRow& r_bar, float p_reserve);
    void _draw_mesh_view(ToolbarRow& r_bar);

    void _draw_empty(ImVec2 p_min, ImVec2 p_max, const char* p_text);
    void draw_contents(EditorContext& ctx) override;
};

}
