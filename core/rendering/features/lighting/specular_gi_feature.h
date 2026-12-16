#pragma once
#include <core/rendering/features/feature.h>
#include <core/rendering/features/lighting/gi_common.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct DiffuseGIFeature;

struct SpecularGIFeature : Feature
{
    static constexpr const char* HISTORY_NAMES[2] = { "GI_SpecularHistory", "GI_SpecularHistoryPrev" };
    static constexpr const char* SAMPLE_NAME = "GI_SpecularSample";
    static constexpr const char* CURRENT_NAME = "GI_SpecularCurrent";
    static constexpr uint32_t FRAME_OFFSET = 8;
    static constexpr const char* OUTPUT_NAME = "GI_Specular";

    const DiffuseGIFeature* diffuse = nullptr;
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass reconstruct_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass filter_pass;
    drivers::DeviceDriverVulkan::Pipeline trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline reconstruct_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;

    drivers::DeviceDriverVulkan::Image history[2];
    GiPersistent persistent;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool history_written = false;
    bool history_valid = false;
    bool active = false;

    void _create_passes();
    bool _fit(RenderGraph& g);

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
