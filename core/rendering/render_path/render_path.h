#pragma once
#include <core/rendering/render_context.h>
#include <core/rendering/render_graph.h>
#include <core/rendering/features/feature.h>
#include <core/rendering/features/present/screenshot_feature.h>
#include <core/base/error.h>

namespace lumen {

struct RenderPath
{
    RenderContext ctx;

    std::vector<Feature*> features;
    uint32_t created_count = 0;
    ScreenshotFeature screenshot;
    bool _registered = false;

    virtual void _register_features() {}
    virtual bool lit() const { return true; }
    virtual uint32_t cache_view() const { return 0; }
    virtual bool reflection_path() const { return false; }
    virtual uint32_t trace_view() const { return 0; }
    Error create_resources();
    void destroy_resources();
    void build(RenderGraph& g, bool p_scene = true);

    virtual ~RenderPath() = default;
};

}
