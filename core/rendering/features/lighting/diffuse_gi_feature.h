#pragma once
#include <core/rendering/features/feature.h>
#include <core/rendering/features/lighting/gi_common.h>
#include <drivers/vulkan/device_driver_vulkan.h>

namespace lumen {

struct DiffuseGIFeature : Feature
{
    static constexpr const char* GUIDE_NAMES[2] = { "GI_Guide", "GI_GuidePrev" };
    static constexpr const char* HISTORY_NAMES[2] = { "GI_DiffuseHistory", "GI_DiffuseHistoryPrev" };
    static constexpr const char* SAMPLE_NAME = "GI_DiffuseSample";
    static constexpr const char* NEAR_NAME = "GI_DiffuseNear";
    static constexpr const char* CURRENT_NAME = "GI_DiffuseCurrent";
    static constexpr const char* OUTPUT_NAME = "GI_Diffuse";
    static constexpr const char* COLOR_NAME = "PrevSceneColor";
    static constexpr const char* SCENE_NAME = "SceneColor";

    RenderGraph::Pass near_pass;
    RenderGraph::Pass trace_pass;
    RenderGraph::Pass reconstruct_pass;
    RenderGraph::Pass temporal_pass;
    RenderGraph::Pass filter_pass;
    drivers::DeviceDriverVulkan::Pipeline near_pipe;
    drivers::DeviceDriverVulkan::Pipeline trace_pipe;
    drivers::DeviceDriverVulkan::Pipeline reconstruct_pipe;
    drivers::DeviceDriverVulkan::Pipeline temporal_pipe;
    drivers::DeviceDriverVulkan::Pipeline filter_pipe;

    drivers::DeviceDriverVulkan::Image guide[2];
    drivers::DeviceDriverVulkan::Image history[2];
    drivers::DeviceDriverVulkan::Image color[2];
    float exposure = 1.0f;
    float color_scale = 1.0f;
    GiPersistent persistent;
    uint32_t parity = 0;
    uint32_t frame = 0;
    bool guide_written = false;
    bool guide_valid = false;
    bool history_written = false;
    bool history_valid = false;
    bool color_written = false;
    bool color_ready = false;
    bool active = false;

    void _create_passes();
    bool _fit(RenderGraph& g);
    void _reset();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
