#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/features/lighting/sdf_reference_feature.h>
#include <core/rendering/features/lighting/gi_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    SunShadowFeature sun_shadow;
    ScreenSpaceFeature screen_space;
    ScreenSpaceCaptureFeature screen_space_capture;
    GlobalSdfFeature global_sdf;
    SdfReferenceFeature sdf_reference;
    GiFeature gi;
    LightingFeature lighting;
    WaterFeature water;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&geometry);
        features.push_back(&sun_shadow);
        features.push_back(&global_sdf);
        sdf_reference.sdf = &global_sdf;
        features.push_back(&sdf_reference);
        features.push_back(&screen_space);
        gi.sdf = &global_sdf;
        gi.screen_space = &screen_space;
        features.push_back(&gi);
        features.push_back(&lighting);
        features.push_back(&water);
        screen_space_capture.owner = &screen_space;
        features.push_back(&screen_space_capture);
        features.push_back(&post);
    }
};

}
