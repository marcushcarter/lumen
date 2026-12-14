#pragma once
#include <core/rendering/render_path/scene_render_path.h>
#include <core/rendering/features/editor/debug_view_feature.h>
#include <core/rendering/features/editor/grid_feature.h>
#include <core/rendering/features/editor/preview_output_feature.h>

namespace lumen {

struct PreviewRenderPath : SceneRenderPath
{
    DebugViewFeature debug;
    GridFeature grid;
    PreviewOutputFeature output;

    void _register_features() override {
        SceneRenderPath::_register_features();
        debug.water = &water;
        debug.trace = &trace;
        features.push_back(&debug);
        features.push_back(&grid);
        features.push_back(&lines);
        features.push_back(&output);
    }
};

}
