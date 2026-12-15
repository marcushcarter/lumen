#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/post/upscale_feature.h>
#include <core/rendering/features/post/motion_blur_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/water/water_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    SunShadowFeature sun_shadow;
    LightingFeature lighting;
    WaterFeature water;
    UpscaleFeature upscale;
    MotionBlurFeature motion_blur;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&geometry);
        features.push_back(&sun_shadow);
        features.push_back(&lighting);
        features.push_back(&water);
        features.push_back(&upscale);
        features.push_back(&motion_blur);
        features.push_back(&post);
        post.motion_blur = &motion_blur;
    }
};

}
