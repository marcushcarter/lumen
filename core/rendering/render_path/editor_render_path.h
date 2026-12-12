#pragma once
#include <core/rendering/render_path/scene_render_path.h>
#include <core/rendering/features/editor/debug_view_feature.h>
#include <core/rendering/features/editor/debug_view.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/features/editor/grid_feature.h>
#include <core/rendering/features/editor/pick_feature.h>
#include <core/rendering/features/editor/outline_feature.h>
#include <core/rendering/features/present/imgui_feature.h>

namespace lumen {

struct EditorRenderPath : SceneRenderPath
{
    DebugViewFeature debug;
    GridFeature grid;
    PickFeature pick;
    OutlineFeature outline;

    ImGuiFeature ui;

    bool lit() const override {
        if (!debug.enabled) return true;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        return d.op == DebugViewOp::COPY || (d.inputs & DebugViewInputs::LIT);
    }

    uint32_t cache_view() const override {
        if (!debug.enabled) return 0;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        if (d.inputs & DebugViewInputs::GI_CACHE_CELLS) return 1;
        if (d.inputs & DebugViewInputs::GI_CACHE_IRRADIANCE) return 2;
        if (d.inputs & DebugViewInputs::GI_CACHE_SAMPLES) return 3;
        if (d.inputs & DebugViewInputs::GI_CACHE_FRAME_SAMPLES) return 4;
        return 0;
    }
    bool reflection_path() const override {
        if (!debug.enabled) return false;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        return d.inputs & DebugViewInputs::REFLECTION_PATH;
    }

    uint32_t trace_view() const override {
        if (!debug.enabled) return 0;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        if (d.inputs & DebugViewInputs::TRACE) return TRACE_VIEW_PROXY;
        if (d.inputs & DebugViewInputs::SDF) return TRACE_VIEW_SDF;
        return 0;
    }

    void _register_features() override {
        SceneRenderPath::_register_features();
        ui.viewport = "Viewport";
        ui.viewport_fallback = "DisplayColor";
        debug.water = &water;
        debug.trace = &trace;
        features.push_back(&debug);
        features.push_back(&grid);
        features.push_back(&lines);
        features.push_back(&outline);
        features.push_back(&pick);
        features.push_back(&ui);
    }
};

}
