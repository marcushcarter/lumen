#pragma once
#include <core/rendering/render_path/scene_render_path.h>
#include <core/rendering/features/editor/thumbnail_capture_feature.h>
#include <algorithm>

namespace lumen {

struct ThumbnailRenderPath : SceneRenderPath
{
    ThumbnailCaptureFeature capture;

    void _register_features() override {
        SceneRenderPath::_register_features();
        features.erase(std::remove(features.begin(), features.end(), &sdf_reference), features.end());
        features.erase(std::remove(features.begin(), features.end(), &sdf_view), features.end());
        features.push_back(&capture);
    }
};

}
