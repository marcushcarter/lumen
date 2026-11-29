#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/screen_gi_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    SunShadowFeature sun_shadow;
    ScreenGiFeature screen_gi;
    LightingFeature lighting;
    WaterFeature water;
    ScreenGiHistoryFeature screen_gi_history;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        screen_gi_history.gi = &screen_gi;
        features.push_back(&geometry);
        features.push_back(&sun_shadow);
        features.push_back(&screen_gi);
        features.push_back(&lighting);
        features.push_back(&water);
        features.push_back(&screen_gi_history);
        features.push_back(&post);
    }
};

}
