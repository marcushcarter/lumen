#pragma once
#include <core/rendering/render_path/render_path.h>
#include <core/rendering/features/geometry/geometry_feature.h>
#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/post/upscale_feature.h>
#include <core/rendering/features/post/motion_blur_feature.h>
#include <core/rendering/features/debug/debug_lines_feature.h>
#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/features/lighting/specular_gi_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/features/lighting/radiance_cache_feature.h>

namespace lumen {

struct SceneRenderPath : RenderPath
{
    GeometryFeature geometry;
    SdfFeature sdf;
    SunShadowFeature sun_shadow;
    RadianceCacheFeature radiance_cache;
    DiffuseGIFeature diffuse_gi;
    SpecularGIFeature specular_gi;
    LightingFeature lighting;
    UpscaleFeature upscale;
    MotionBlurFeature motion_blur;
    PostProcessFeature post;
    DebugLinesFeature lines;

    void _register_features() override {
        features.push_back(&geometry);
        features.push_back(&sdf);
        features.push_back(&radiance_cache);
        features.push_back(&sun_shadow);
        features.push_back(&diffuse_gi);
        features.push_back(&specular_gi);
        features.push_back(&lighting);
        features.push_back(&upscale);
        features.push_back(&motion_blur);
        features.push_back(&post);
        post.motion_blur = &motion_blur;
        specular_gi.diffuse = &diffuse_gi;
        lighting.diffuse = &diffuse_gi;
        diffuse_gi.cache = &radiance_cache;
    }
};

}
