#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/rt_reference_feature.h>
#include <core/rendering/features/lighting/rt_gi_feature.h>
#include <core/rendering/features/lighting/rt_reflection_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    SunShadowFeature sun_shadow;
    RtReferenceFeature rt_reference;
    RtGiFeature rt_gi;
    RtReflectionFeature rt_reflection;
    RtGiCaptureFeature rt_gi_capture;
    LightingFeature lighting;
    WaterFeature water;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&geometry);
        features.push_back(&sun_shadow);
        features.push_back(&rt_gi);
        rt_reflection.gi = &rt_gi;
        features.push_back(&rt_reflection);
        features.push_back(&lighting);
        features.push_back(&rt_reference);
        features.push_back(&water);
        rt_gi_capture.owner = &rt_gi;
        features.push_back(&rt_gi_capture);
        features.push_back(&post);
    }
};

}
