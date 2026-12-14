#pragma once
#include <core/base/error.h>
#include <core/rendering/debug_draw.h>
#include <core/rendering/render_view.h>
#include <imgui.h>

namespace lumen {

struct EditorContext;
struct PreviewRenderPath;
struct Scene;
struct Camera;

struct PreviewView
{
    static constexpr uint32_t MAX_SIZE = 4096;

    RenderView view;
    PreviewRenderPath* path = nullptr;
    DebugDraw lines;
    bool grid = true;
    uint32_t debug_view = 0;

    Error _ensure(EditorContext& ctx, uint32_t p_width, uint32_t p_height);
    void reset();
    void destroy(EditorContext& ctx);
    void draw(EditorContext& ctx, const Scene& p_scene, const Camera& p_camera, ImVec2 p_min, ImVec2 p_max);
};

}
