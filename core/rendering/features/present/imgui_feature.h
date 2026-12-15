#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <utility>
#include <vector>

namespace lumen {

struct ImGuiFeature : Feature
{
    const char* viewport = nullptr;
    const char* viewport_fallback = nullptr;
    bool overlay = false;
    RenderGraph::Pass ui_pass;
    VkDescriptorSetLayout hdr_set_layout = VK_NULL_HANDLE;
    VkPipelineLayout hdr_layout = VK_NULL_HANDLE;
    VkPipeline hdr_pipe = VK_NULL_HANDLE;
    VkFormat hdr_format = VK_FORMAT_UNDEFINED;
    std::vector<std::pair<uint64_t, VkPipeline>> retired;

    ImGuiFeature() { scene = false; }

    const char* viewport_image(RenderGraph& g) const;
    void _create_hdr_pipeline();

    Error create_resources() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
