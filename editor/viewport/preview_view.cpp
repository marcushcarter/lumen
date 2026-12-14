#include <editor/viewport/preview_view.h>
#include <core/rendering/renderer.h>
#include <core/rendering/render_path/preview_render_path.h>
#include <core/settings/settings_apply.h>
#include <core/settings/user_settings.h>
#include <drivers/imgui/imgui_driver.h>
#include <editor/application/editor_context.h>
#include <editor/ui/ui_style.h>
#include <imgui_internal.h>

namespace lumen {

Error PreviewView::_ensure(EditorContext& ctx, uint32_t p_width, uint32_t p_height)
{
    using enum Error;
    Renderer& r = *ctx.renderer;
    if (path) return r._view_set_size(view, p_width, p_height);

    Error err = r.view_create(view, p_width, p_height);
    LUMEN_ERR_FAIL_COND_V(err != OK, err);
    const UserSettings settings;
    settings_apply_view(settings, view);

    path = new PreviewRenderPath();
    path->ctx = r.make_context(view);
    err = path->create_resources();
    if (err != OK) {
        delete path;
        path = nullptr;
        r.view_destroy(view);
        log_write("PreviewView: render path creation failed.");
        return err;
    }
    view.path = path;
    settings_apply_path(settings, *path);
    return OK;
}

void PreviewView::reset()
{
    view.camera_cut_pending = true;
    if (!path) return;
    path->gi.reset();
    path->gi_cache.reset = true;
}

void PreviewView::destroy(EditorContext& ctx)
{
    if (!path) return;
    path->destroy_resources();
    delete path;
    path = nullptr;
    view.path = nullptr;
    if (ctx.renderer) ctx.renderer->view_destroy(view);
}

void PreviewView::draw(EditorContext& ctx, const Scene& p_scene, const Camera& p_camera, ImVec2 p_min, ImVec2 p_max)
{
    const UiStyle& ui = ui_style();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p_min, p_max, ui.color.viewport_back);
    const ImVec2 size(p_max.x - p_min.x, p_max.y - p_min.y);
    if (size.x < 2.0f || size.y < 2.0f || !ctx.renderer) return;

    const uint32_t w = (uint32_t)ImClamp(size.x, 1.0f, (float)MAX_SIZE);
    const uint32_t h = (uint32_t)ImClamp(size.y, 1.0f, (float)MAX_SIZE);
    if (_ensure(ctx, w, h) != Error::OK) return;

    view.camera = p_camera;
    const ImVec4 gc = ui_vec4(ui.color.grid);
    const ImVec4 xc = ui_vec4(ui.color.axis_x);
    const ImVec4 zc = ui_vec4(ui.color.axis_z);
    path->grid.show_grid = grid;
    path->grid.show_axes = grid;
    path->grid.grid_color = vec4(gc.x, gc.y, gc.z, gc.w);
    path->grid.axis_x_color = vec4(xc.x, xc.y, xc.z, xc.w);
    path->grid.axis_z_color = vec4(zc.x, zc.y, zc.z, zc.w);
    path->lines.mask = (uint32_t)DebugCategory::GENERAL | (uint32_t)DebugCategory::COLLISION | (uint32_t)DebugCategory::BONES;
    path->debug.view = debug_view;
    lines.consume(view.frame.debug_lines, ImGui::GetIO().DeltaTime);
    if (ctx.renderer->view_render(view, p_scene) != Error::OK) return;

    const char* image = editor_overlay_target(view.graph);
    RenderGraph::ImageResource* res = image ? view.graph.image_resource(image) : nullptr;
    if (!res || !res->image || res->image->state.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) return;
    if (const VkDescriptorSet set = ctx.imgui->texture_cache.get(res->image->image_view)) dl->AddImage((ImTextureID)set, p_min, p_max, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
}

}
