#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/advanced_lighting.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/features/lighting/surfel_feature.h>
#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    TraceSceneFeature trace;
    SunShadowFeature sun_shadow;
    ScreenSpaceFeature screen_space;
    ScreenSpaceCaptureFeature screen_space_capture;
    SurfelFeature surfels;
    LightingFeature lighting;
    WaterFeature water;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&geometry);
        features.push_back(&trace);
        features.push_back(&sun_shadow);
        features.push_back(&screen_space);
        if constexpr (ADVANCED_LIGHTING) features.push_back(&surfels);
        features.push_back(&lighting);
        features.push_back(&water);
        screen_space_capture.owner = &screen_space;
        features.push_back(&screen_space_capture);
        features.push_back(&post);
    }
};

}
