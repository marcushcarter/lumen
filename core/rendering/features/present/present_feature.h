#pragma once
#include <core/rendering/features/feature.h>
#include <utility>
#include <vector>

namespace lumen {

struct PresentFeature : Feature
{
    const char* source = nullptr;
    const char* _read = "DisplayColor";
    RenderGraph::Pass present_pass;
    drivers::DeviceDriverVulkan::Pipeline blit_pipe;
    VkFormat blit_format = VK_FORMAT_UNDEFINED;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Pipeline>> retired;

    void _create_blit_pipeline();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
