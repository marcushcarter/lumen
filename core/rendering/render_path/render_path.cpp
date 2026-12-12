#include <core/rendering/render_path/render_path.h>
#include <core/rendering/frame_data.h>

namespace lumen {

Error RenderPath::create_resources()
{
    using enum Error;
    if (!_registered) {
        _register_features();
        _registered = true;
    }
    if (features.empty()) log_write("RenderPath: no features registered.");

    created_count = 0;
    for (size_t i = 0; i < features.size(); ++i) {
        features[i]->ctx = &ctx;
        if (Error e = features[i]->create_resources(); e != OK) {
            destroy_resources();
            return e;
        }
        created_count = static_cast<uint32_t>(i + 1);
    }
    screenshot.ctx = &ctx;
    if (Error e = screenshot.create_resources(); e != OK) {
        destroy_resources();
        return e;
    }

    ctx.graph->begin(0);
    for (Feature* f : features) f->build(*ctx.graph);
    ctx.graph->begin(0);

    const uint32_t failures_before = ctx.dd->pipeline_failures;
    for (uint32_t i = 0; i < created_count; ++i) {
        if (Error e = features[i]->create_pipelines(); e != OK) {
            destroy_resources();
            return e;
        }
    }
    if (ctx.dd->pipeline_failures != failures_before) {
        log_write("RenderPath: %u pipeline(s) failed to create.", ctx.dd->pipeline_failures - failures_before);
        destroy_resources();
        return FAILED;
    }
    return OK;
}

void RenderPath::destroy_resources()
{
    screenshot.destroy_resources();
    for (uint32_t i = created_count; i-- > 0; ) features[i]->destroy_resources();
    created_count = 0;
}

void RenderPath::build(RenderGraph& g, bool p_scene)
{
    if (ctx.frame) {
        ctx.frame->lit = lit();
        ctx.frame->cache_view = cache_view();
        ctx.frame->reflection_path = reflection_path();
        ctx.frame->trace_view = trace_view();
    }
    for (Feature* f : features) {
        if (f->enabled && (p_scene || !f->scene)) f->build(g);
    }
    screenshot.build(g);
}

}
