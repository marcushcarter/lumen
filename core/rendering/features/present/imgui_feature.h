#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct ImGuiFeature : Feature
{
    const char* viewport = nullptr;
    const char* viewport_fallback = nullptr;
    bool overlay = false;
    RenderGraph::Pass ui_pass;

    ImGuiFeature() { scene = false; }

    const char* viewport_image(RenderGraph& g) const;
    Error create_resources() override;
    void build(RenderGraph& g) override;
};

}
