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
        if (d.inputs & (DebugViewInputs::SDF | DebugViewInputs::SDF_ALBEDO | DebugViewInputs::SDF_GBUFFER | DebugViewInputs::SDF_RAYMARCH)) return false;
        return d.op == DebugViewOp::COPY || (d.inputs & DebugViewInputs::LIT);
    }

    uint32_t sdf_view() const override {
        if (!debug.enabled) return 0;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        if (d.inputs & DebugViewInputs::SDF) return 1;
        if (d.inputs & DebugViewInputs::SDF_ALBEDO) return 2;
        if (d.inputs & DebugViewInputs::SDF_RAYMARCH) return SDF_VIEW_RAYMARCH;
        return (d.inputs & DebugViewInputs::SDF_GBUFFER) ? 3 : 0;
    }
    uint32_t surfel_view() const override {
        if (!debug.enabled) return 0;
        const DebugView& d = DEBUG_VIEWS[debug.view < (uint32_t)DEBUG_VIEW_COUNT ? debug.view : 0];
        if (d.inputs & DebugViewInputs::SURFEL_IRRADIANCE) return 2;
        if (d.inputs & DebugViewInputs::SURFEL_SAMPLES) return 3;
        if (d.inputs & DebugViewInputs::SURFEL_BLENDED) return 4;
        if (d.inputs & DebugViewInputs::SURFEL_RTGI_RAYS) return 5;
        if (d.inputs & DebugViewInputs::SURFEL_RTGI_SAMPLES) return 6;
        if (d.inputs & DebugViewInputs::SURFEL_RAY_BUDGET) return 7;
        if (d.inputs & DebugViewInputs::SURFEL_NOISE) return 8;
        return (d.inputs & DebugViewInputs::SURFELS) ? 1 : 0;
    }
    void _register_features() override {
        SceneRenderPath::_register_features();
        ui.viewport = "Viewport";
        ui.viewport_fallback = "DisplayColor";
        debug.water = &water;
        features.push_back(&debug);
        features.push_back(&grid);
        features.push_back(&lines);
        features.push_back(&outline);
        features.push_back(&pick);
        features.push_back(&ui);
    }
};

}
