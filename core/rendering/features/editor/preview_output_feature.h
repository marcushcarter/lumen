#pragma once
#include <core/rendering/features/feature.h>
#include <core/rendering/features/editor/editor_overlay.h>

namespace lumen {

struct PreviewOutputFeature : Feature
{
    RenderGraph::Pass output_pass;

    Error create_resources() override
    {
        output_pass.name = "PreviewOutput";
        output_pass.category = PASS_CATEGORY_EDITOR;
        output_pass.never_cull = true;
        output_pass.setup = [](RenderGraph::Builder& b) {
            if (const char* image = editor_overlay_target(*b.graph)) b.read_image(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        output_pass.execute = [](RenderGraph::CommandList&) {};
        return Error::OK;
    }

    void build(RenderGraph& g) override { g.add(&output_pass); }
};

}
