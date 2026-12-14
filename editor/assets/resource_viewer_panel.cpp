#include <editor/assets/resource_viewer_panel.h>
#include <core/assets/asset_common.h>
#include <core/assets/ltexture.h>
#include <core/project/project.h>
#include <core/rendering/renderer.h>
#include <drivers/imgui/imgui_driver.h>
#include <editor/documents/animation/animation_document.h>
#include <core/rendering/features/editor/debug_view.h>
#include <editor/assets/asset_field.h>
#include <editor/documents/document_manager.h>
#include <editor/documents/material/material_document.h>
#include <editor/documents/mesh/mesh_document.h>
#include <editor/documents/scene/editor_selection.h>
#include <editor/ui/ui_widgets.h>
#include <core/base/strings.h>
#include <editor/ui/toolbar_row.h>
#include <editor/ui/ui_style.h>
#include <toml++/toml.hpp>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace lumen {

using Image = drivers::DeviceDriverVulkan::Image;

static void _draw_checker(ImDrawList* p_dl, ImVec2 p_min, ImVec2 p_max, ImVec2 p_clip_min, ImVec2 p_clip_max)
{
    const ImVec2 v0(std::max(p_min.x, p_clip_min.x), std::max(p_min.y, p_clip_min.y));
    const ImVec2 v1(std::min(p_max.x, p_clip_max.x), std::min(p_max.y, p_clip_max.y));
    if (v0.x >= v1.x || v0.y >= v1.y) return;

    const float s = ResourceViewerPanel::CHECKER_SIZE;
    p_dl->AddRectFilled(v0, v1, IM_COL32(58, 58, 58, 255));
    const int x0 = (int)std::floor((v0.x - p_min.x) / s);
    const int y0 = (int)std::floor((v0.y - p_min.y) / s);
    const int x1 = (int)std::ceil((v1.x - p_min.x) / s);
    const int y1 = (int)std::ceil((v1.y - p_min.y) / s);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0 + ((x0 + y) & 1 ? 0 : 1); x < x1; x += 2) {
            const ImVec2 a(std::max(p_min.x + x * s, v0.x), std::max(p_min.y + y * s, v0.y));
            const ImVec2 b(std::min(p_min.x + (x + 1) * s, v1.x), std::min(p_min.y + (y + 1) * s, v1.y));
            p_dl->AddRectFilled(a, b, IM_COL32(84, 84, 84, 255));
        }
    }
}

ResourceViewerPanel::ResourceViewerPanel() = default;
ResourceViewerPanel::~ResourceViewerPanel() = default;

bool ResourceViewerPanel::_close_current(EditorContext& ctx)
{
    if (document) {
        if (document->dirty() && !DocumentManager::_confirm_discard(ctx, *document)) return false;
        document->destroy(ctx);
        document.reset();
        scrubbing = false;
    }
    _release_views(ctx);
    kind = ViewerKind::NONE;
    guid = {};
    path.clear();
    _title.clear();
    return true;
}

bool ResourceViewerPanel::close(EditorContext& ctx)
{
    if (!_close_current(ctx)) return false;
    inspecting = false;
    return true;
}

bool ResourceViewerPanel::open_texture(EditorContext& ctx, Guid p_guid, const std::filesystem::path& p_path)
{
    if (kind == ViewerKind::TEXTURE && guid == p_guid) return true;
    if (!_close_current(ctx)) return false;
    kind = ViewerKind::TEXTURE;
    guid = p_guid;
    path = p_path;
    _title = p_path.filename().string();
    channels = TextureViewer::CHANNEL_ALL;
    zoom = 1.0f;
    pan = ImVec2(0.0f, 0.0f);
    _fit_pending = true;

    std::string usage;
    _source.clear();
    try {
        const toml::table tbl = toml::parse_file(p_path.string());
        usage = tbl[asset_type_section(AssetType::TEXTURE)]["usage"].value_or(std::string());
        _source = tbl["import"]["source"].value_or(std::string());
    } catch (const toml::parse_error&) {}
    std::error_code ec;
    const uintmax_t bytes = ctx.project ? std::filesystem::file_size(ctx.project->content_path(p_guid), ec) : 0;
    _disk_size = ec ? 0 : (uint64_t)bytes;
    normal_view = usage == texture_usage_name(TextureUsage::NORMAL);
    return true;
}

template <class T>
static std::unique_ptr<AssetDocument> _make_document()
{
    auto doc = std::make_unique<T>();
    doc->kind = T::KIND;
    return doc;
}

bool ResourceViewerPanel::open_document(EditorContext& ctx, ViewerKind p_kind, Guid p_guid, const std::filesystem::path& p_path)
{
    if (kind == p_kind && guid == p_guid) return true;
    if (!_close_current(ctx)) return false;
    std::unique_ptr<AssetDocument> doc;
    switch (p_kind) {
        case ViewerKind::ANIMATION: doc = _make_document<AnimationDocument>(); break;
        case ViewerKind::MESH: doc = _make_document<MeshDocument>(); break;
        case ViewerKind::MATERIAL: doc = _make_document<MaterialDocument>(); break;
        default: return false;
    }
    doc->guid = p_guid;
    doc->path = p_path;
    if (doc->create(ctx) != Error::OK) return false;
    doc->_created = true;
    doc->orbit.yaw = 0.0f;
    doc->orbit.update();
    doc->viewport.camera = &doc->orbit.camera;
    doc->viewport.drag.left_rotate = false;
    doc->viewport.drag.keys = false;
    doc->viewport.drag.can_pan = p_kind == ViewerKind::MESH;
    doc->viewport.drag.can_zoom = p_kind == ViewerKind::MESH;
    document = std::move(doc);
    kind = p_kind;
    guid = p_guid;
    path = p_path;
    _title = p_path.filename().string();
    preview.reset();
    return true;
}

void ResourceViewerPanel::release(EditorContext& ctx)
{
    if (document) {
        document->destroy(ctx);
        document.reset();
    }
    _release_views(ctx);
    preview.destroy(ctx);
    kind = ViewerKind::NONE;
    guid = {};
    path.clear();
    _title.clear();
    inspecting = false;
}

void ResourceViewerPanel::reload(EditorContext& ctx)
{
    if (!document || document->dirty()) return;
    const ViewerKind k = kind;
    const Guid g = guid;
    const std::filesystem::path p = path;
    const OrbitCamera orbit = document->orbit;
    _close_current(ctx);
    if (open_document(ctx, k, g, p)) document->restore_view(orbit);
}

AnimationDocument* ResourceViewerPanel::animation() const
{
    return kind == ViewerKind::ANIMATION ? static_cast<AnimationDocument*>(document.get()) : nullptr;
}

void ResourceViewerPanel::inspect(EditorContext& ctx)
{
    if (kind == ViewerKind::NONE) return;
    inspecting = true;
    if (ctx.selection && !ctx.selection->empty()) ctx.selection->clear();
    if (ctx.selection) _seen_selection = ctx.selection->version;
}

void ResourceViewerPanel::sync_inspect(EditorContext& ctx)
{
    if (kind == ViewerKind::NONE) {
        inspecting = false;
        return;
    }
    if (!ctx.selection || ctx.selection->version == _seen_selection) return;
    _seen_selection = ctx.selection->version;
    if (!ctx.selection->empty() || ctx.selection->scene) inspecting = false;
}

bool ResourceViewerPanel::dirty() const
{
    return document && document->dirty();
}

Error ResourceViewerPanel::save(EditorContext& ctx)
{
    return document ? document->save(ctx) : Error::OK;
}

void ResourceViewerPanel::draw_properties(EditorContext& ctx)
{
    if (kind == ViewerKind::TEXTURE) {
        _draw_texture_info(ctx);
        return;
    }
    if (!document) return;
    if (Panel* details = document->details()) details->draw_contents(ctx);
}

void ResourceViewerPanel::_draw_texture_info(EditorContext& ctx)
{
    ui_field_push_style();
    if (ui_category("Info")) {
        ImGui::Text("Name: %s", _title.c_str());
        ImGui::Text("Type: Texture");
        if (_disk_size) ImGui::Text("Disk Size: %s", fmt_bytes(_disk_size));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("Source: %s", _source.empty() ? "None" : _source.c_str());
        ImGui::PopTextWrapPos();
        if (const LTexture* tex = texture(ctx)) {
            const Image& image = tex->image;
            char format[64];
            TextureViewer::format_name(image.format, format, sizeof(format));
            ImGui::Text("Resolution: %u x %u", image.extent.width, image.extent.height);
            ImGui::Text("Format: %s", format);
            ImGui::Text("Mips: %u", image.mip_levels);
            ImGui::Text("Memory: %s", fmt_bytes(image.mem_req.size));
        } else {
            ImGui::TextDisabled("Not loaded");
        }
    }
    ui_category_flush();
    ui_field_pop_style();
}

const LTexture* ResourceViewerPanel::texture(EditorContext& ctx) const
{
    return kind == ViewerKind::TEXTURE && ctx.renderer ? ctx.renderer->textures.get(guid) : nullptr;
}

uint8_t ResourceViewerPanel::visible_channels(EditorContext& ctx) const
{
    const LTexture* tex = texture(ctx);
    if (!tex) return 0;
    const uint8_t mask = channels & TextureViewer::channel_mask(TextureViewer::channel_count(tex->image.format));
    return normal_view ? mask | TextureViewer::VIEW_NORMAL : mask;
}

void ResourceViewerPanel::draw_contents(EditorContext& ctx)
{
    const UiStyle& ui = ui_style();
    const LTexture* tex = texture(ctx);
    const VkImage image = tex ? tex->image.image : VK_NULL_HANDLE;
    if (image != _image) {
        _release_views(ctx);
        _image = image;
    }

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float bar_h = ui.row;
    const ImVec2 canvas_max(origin.x + avail.x, origin.y + ImMax(0.0f, avail.y - bar_h));

    switch (kind) {
        case ViewerKind::TEXTURE: _draw_texture_canvas(ctx, origin, canvas_max); break;
        case ViewerKind::NONE: _draw_empty(origin, canvas_max, "Double-click an asset to view it."); break;
        default: _draw_document_canvas(ctx, origin, canvas_max); break;
    }

    ImGui::SetCursorScreenPos(ImVec2(origin.x, canvas_max.y));
    ImGui::BeginChild("##viewer_bar", ImVec2(avail.x, bar_h), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    switch (kind) {
        case ViewerKind::TEXTURE: _draw_texture_toolbar(ctx); break;
        case ViewerKind::NONE: {
            ToolbarRow bar;
            bar.begin();
            bar.end();
            break;
        }
        default: _draw_document_toolbar(ctx); break;
    }
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::EndChild();
}

void ResourceViewerPanel::_draw_empty(ImVec2 p_min, ImVec2 p_max, const char* p_text)
{
    const UiStyle& ui = ui_style();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 size(p_max.x - p_min.x, p_max.y - p_min.y);
    if (size.x < 1.0f || size.y < 1.0f) return;
    dl->AddRectFilled(p_min, p_max, ui.color.sunken);
    const ImVec2 ts = ImGui::CalcTextSize(p_text);
    dl->PushClipRect(p_min, p_max, true);
    dl->AddText(ImVec2(ImFloor(p_min.x + (size.x - ts.x) * 0.5f), ImFloor(p_min.y + (size.y - ts.y) * 0.5f)), ui.color.text_dim, p_text);
    dl->PopClipRect();
}

void ResourceViewerPanel::_draw_texture_toolbar(EditorContext& ctx)
{
    static constexpr const char* LABELS[4] = { "R##channel_r", "G##channel_g", "B##channel_b", "A##channel_a" };
    static constexpr const char* TIPS[4] = { "Red", "Green", "Blue", "Alpha" };
    const LTexture* tex = texture(ctx);
    const uint8_t available = tex ? TextureViewer::channel_mask(TextureViewer::channel_count(tex->image.format)) : 0;

    ToolbarRow bar;
    bar.begin();
    for (uint32_t i = 0; i < 4; i++) {
        const uint8_t bit = (uint8_t)(1u << i);
        const bool enabled = (available & bit) != 0;
        if (bar.button(LABELS[i], enabled ? TIPS[i] : "Not in this texture", enabled && (channels & bit), enabled)) channels ^= bit;
    }
    bar.gap();
    if (tex) {
        char info[64];
        std::snprintf(info, sizeof(info), "%ux%u  %.0f%%", tex->image.extent.width, tex->image.extent.height, zoom * 100.0f);
        bar.text(info);
    }
    bar.end();
}

void ResourceViewerPanel::_draw_texture_canvas(EditorContext& ctx, ImVec2 p_min, ImVec2 p_max)
{
    const UiStyle& ui = ui_style();
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 size(p_max.x - p_min.x, p_max.y - p_min.y);
    if (size.x < 1.0f || size.y < 1.0f) return;

    const LTexture* tex = texture(ctx);
    if (!tex) {
        _draw_empty(p_min, p_max, "Texture is not loaded.");
        return;
    }
    _draw_checker(dl, p_min, p_max, p_min, p_max);

    const Image& image = tex->image;
    const float w = (float)image.extent.width;
    const float h = (float)image.extent.height;
    if (w < 1.0f || h < 1.0f) return;
    const ImVec2 center(p_min.x + size.x * 0.5f, p_min.y + size.y * 0.5f);

    ImGui::SetCursorScreenPos(p_min);
    ImGui::InvisibleButton("##texture_canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActive()) {
        pan.x += io.MouseDelta.x;
        pan.y += io.MouseDelta.y;
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left) || ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) _fit_pending = true;

    if (_fit_pending) {
        zoom = std::clamp(std::min(size.x / w, size.y / h), MIN_ZOOM, MAX_ZOOM);
        pan = ImVec2(0.0f, 0.0f);
        _fit_pending = false;
    }

    if (hovered && io.MouseWheel != 0.0f) {
        const float next = std::clamp(zoom * std::pow(ZOOM_STEP, io.MouseWheel), MIN_ZOOM, MAX_ZOOM);
        const ImVec2 rel((io.MousePos.x - center.x - pan.x) / zoom, (io.MousePos.y - center.y - pan.y) / zoom);
        pan.x = io.MousePos.x - center.x - rel.x * next;
        pan.y = io.MousePos.y - center.y - rel.y * next;
        zoom = next;
    }

    const ImVec2 p0(std::floor(center.x + pan.x - w * zoom * 0.5f), std::floor(center.y + pan.y - h * zoom * 0.5f));
    const ImVec2 p1(p0.x + w * zoom, p0.y + h * zoom);

    dl->PushClipRect(p_min, p_max, true);
    const TextureViewer& viewer = *ctx.texture_viewer;
    const VkSampler sampler = zoom >= 1.0f ? viewer.sampler_nearest.sampler : viewer.sampler_linear.sampler;
    const VkDescriptorSet set = ctx.imgui->texture_cache.get(_view(ctx, image), sampler);
    if (set) dl->AddImage((ImTextureID)set, p0, p1);
    dl->AddRect(ImVec2(p0.x - 1.0f, p0.y - 1.0f), ImVec2(p1.x + 1.0f, p1.y + 1.0f), ui.color.line);
    if (!_title.empty()) dl->AddText(ImVec2(p_min.x + ui.space.md, p_min.y + ui.space.md), ui.color.text_dim, _title.c_str());
    dl->PopClipRect();
}

void ResourceViewerPanel::_draw_document_canvas(EditorContext& ctx, ImVec2 p_min, ImVec2 p_max)
{
    const UiStyle& ui = ui_style();
    const ImVec2 size(p_max.x - p_min.x, p_max.y - p_min.y);
    if (size.x < 2.0f || size.y < 2.0f || !document) return;
    AssetDocument& doc = *document;

    if (kind == ViewerKind::MATERIAL) static_cast<MaterialDocument&>(doc).fit(ctx, size.x / size.y);
    preview.grid = doc.viewport.allow_grid;
    preview.debug_view = kind == ViewerKind::MESH ? mesh_view : 0;
    if (doc.viewport.debug_lines) doc.viewport.debug_lines(preview.lines);
    preview.draw(ctx, doc.preview, doc.orbit.camera, p_min, p_max);

    doc.viewport.input(p_min, p_max);
    if (doc.viewport.hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) inspect(ctx);
    doc.on_tick(ctx);
    doc.tick(ctx, ImGui::GetIO().DeltaTime);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(p_min, p_max, true);
    if (!_title.empty()) dl->AddText(ImVec2(p_min.x + ui.space.md, p_min.y + ui.space.md), ui.color.text_dim, _title.c_str());
    dl->PopClipRect();
}

void ResourceViewerPanel::_draw_animation_controls(ToolbarRow& r_bar, float p_reserve)
{
    AnimationDocument* anim = animation();
    if (!anim) return;
    ClipPlayer& player = anim->player;
    const float duration = anim->clip.duration;

    if (r_bar.button(player.playing ? ICON_FA_PAUSE "###anim_play" : ICON_FA_PLAY "###anim_play", player.playing ? "Pause" : "Play", false, duration > 0.0f)) {
        if (!player.playing && !anim->loop && player.time >= duration) player.time = 0.0f;
        player.playing = !player.playing;
    }
    if (r_bar.button(ICON_FA_REPEAT "##anim_loop", "Loop", anim->loop)) anim->loop = !anim->loop;

    char time[48];
    std::snprintf(time, sizeof(time), "%.2f / %.2fs", player.time, duration);
    const UiStyle& ui = ui_style();
    const float time_w = ImGui::CalcTextSize("000.00 / 000.00s").x;
    const float scrub_w = ImMax(SCRUB_MIN_W, r_bar.inner_max().x - r_bar.x - time_w - p_reserve - ui.header.pad_x - ui.header.item_gap * 2.0f);

    r_bar.item(scrub_w);
    float t = player.time;
    if (ImGui::SliderFloat("##anim_scrub", &t, 0.0f, ImMax(duration, 0.0001f), "", ImGuiSliderFlags_AlwaysClamp | ImGuiSliderFlags_NoRoundToFormat)) player.time = t;
    if (ImGui::IsItemActivated()) {
        was_playing = player.playing;
        player.playing = false;
        scrubbing = true;
    }
    if (scrubbing && ImGui::IsItemDeactivated()) {
        player.playing = was_playing;
        scrubbing = false;
    }
    r_bar.text(time);
}

static uint32_t _debug_view_index(DebugViewOp p_op)
{
    for (uint32_t i = 0; i < (uint32_t)DEBUG_VIEW_COUNT; i++) {
        if (DEBUG_VIEWS[i].op == p_op) return i;
    }
    return 0;
}

void ResourceViewerPanel::_draw_mesh_view(ToolbarRow& r_bar)
{
    const uint32_t views[] = { 0, _debug_view_index(DebugViewOp::TRIANGLES), _debug_view_index(DebugViewOp::CLUSTERS) };
    if (mesh_view >= (uint32_t)DEBUG_VIEW_COUNT) mesh_view = 0;
    if (!r_bar.dropdown("##mesh_view", DEBUG_VIEWS[mesh_view].name)) return;
    for (uint32_t v : views) {
        if (ImGui::Selectable(DEBUG_VIEWS[v].name, v == mesh_view)) mesh_view = v;
    }
    r_bar.end_dropdown();
}

void ResourceViewerPanel::_draw_document_toolbar(EditorContext& ctx)
{
    ToolbarRow bar;
    bar.begin();
    if (kind == ViewerKind::MESH) _draw_mesh_view(bar);
    AnimationDocument* anim = animation();
    const float mesh_w = anim ? ImFloor(ImGui::GetFontSize() * MESH_FIELD_EMS) : 0.0f;
    _draw_animation_controls(bar, mesh_w);
    if (anim) {
        bar.item(mesh_w);
        asset_field(ctx, nullptr, "###viewer_preview_mesh", anim->preview_mesh, AssetType::MESH, "Preview Mesh");
    }
    bar.end();
}

VkImageView ResourceViewerPanel::_view(EditorContext& ctx, const Image& p_image)
{
    const uint8_t mask = visible_channels(ctx);
    for (const View& v : _views) {
        if (v.mask == mask) return v.view;
    }
    const VkImageView view = ctx.texture_viewer->create_view(p_image, -1, mask);
    if (view) _views.push_back({ view, mask });
    return view;
}

void ResourceViewerPanel::_release_views(EditorContext& ctx)
{
    if (ctx.texture_viewer) {
        for (const View& v : _views) ctx.texture_viewer->retire(ctx, v.view);
    }
    _views.clear();
    _image = VK_NULL_HANDLE;
}

}
