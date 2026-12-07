#pragma once
#include <core/rendering/render_path/scene_render_path.h>
#include <core/rendering/features/present/present_feature.h>
#include <core/rendering/features/present/imgui_feature.h>

namespace lumen {

struct GameRenderPath : SceneRenderPath
{
    PresentFeature present;
    ImGuiFeature ui;

    void _register_features() override {
        SceneRenderPath::_register_features();
        features.push_back(&lines);
        features.push_back(&present);
        ui.overlay = true;
        features.push_back(&ui);
    }
};

}
