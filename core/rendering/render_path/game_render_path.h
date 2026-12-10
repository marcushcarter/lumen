#pragma once
#include <core/rendering/render_path/scene_render_path.h>
#include <core/rendering/features/editor/debug_view_feature.h>
#include <core/rendering/features/editor/debug_view.h>
#include <core/rendering/features/present/present_feature.h>
#include <core/rendering/features/present/imgui_feature.h>

namespace lumen {

struct GameRenderPath : SceneRenderPath
{
    DebugViewFeature debug;
    PresentFeature present;
    ImGuiFeature ui;

    bool lit() const override {
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        return d.op == DebugViewOp::COPY || (d.inputs & DebugViewInputs::LIT);
    }

    void _register_features() override {
        SceneRenderPath::_register_features();
        debug.water = &water;
        debug.trace = &trace;
        features.push_back(&debug);
        features.push_back(&lines);
        present.source = "Viewport";
        features.push_back(&present);
        ui.overlay = true;
        features.push_back(&ui);
    }
};

}
