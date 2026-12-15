#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/advanced_lighting.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/atmosphere_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/screen_space_feature.h>
#include <core/rendering/features/lighting/pixel_gi_feature.h>
#include <core/rendering/features/lighting/gi_cache_feature.h>
#include <core/rendering/features/lighting/trace_scene_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    static constexpr bool USE_GI_CACHE = true;

    AtmosphereFeature atmosphere;
    GeometryFeature geometry;
    TraceSceneFeature trace;
    SdfFeature sdf;
    SunShadowFeature sun_shadow;
    ScreenSpaceFeature screen_space;
    ScreenSpaceCaptureFeature screen_space_capture;
    PixelGIFeature gi;
    GiCacheFeature gi_cache;
    GiLateFeature gi_late;
    LightingFeature lighting;
    WaterFeature water;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&atmosphere);
        features.push_back(&geometry);
        features.push_back(&trace);
        if constexpr (ADVANCED_LIGHTING) features.push_back(&sdf);
        features.push_back(&sun_shadow);
        if constexpr (ADVANCED_LIGHTING && USE_GI_CACHE) features.push_back(&gi_cache);
        features.push_back(&screen_space);
        gi.trace = &trace;
        screen_space.trace = &trace;
        gi_late.gi = &gi;
        if constexpr (ADVANCED_LIGHTING) lighting.gi = &gi;
        if constexpr (USE_GI_CACHE) {
            gi.cache = &gi_cache;
            gi_late.cache = &gi_cache;
            gi_cache.trace = &trace;
            screen_space.cache = &gi_cache;
        }
        if constexpr (ADVANCED_LIGHTING) {
            features.push_back(&gi);
            features.push_back(&gi_late);
        }
        features.push_back(&lighting);
        features.push_back(&water);
        screen_space_capture.owner = &screen_space;
        features.push_back(&screen_space_capture);
        features.push_back(&post);
    }
};

}
