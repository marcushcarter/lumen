#pragma once
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/render_graph.h>
#include <core/rendering/frame_data.h>
#include <core/scene/camera.h>
#include <cstdint>
#include <utility>
#include <vector>

namespace hh {

struct Scene;
struct RenderPath;

struct RenderView
{
    static constexpr float MIN_RENDER_SCALE = 0.25f;
    static constexpr float MAX_RENDER_SCALE = 2.0f;

    RenderGraph graph;
    RenderPath* path = nullptr;

    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t output_width = 0;
    uint32_t output_height = 0;
    float render_scale = 1.0f;
    drivers::Upscaler upscaler = drivers::Upscaler::OFF;
    drivers::UpscaleQuality upscale_quality = drivers::UpscaleQuality::NATIVE_AA;
    uint32_t jitter_index = 0;

    std::vector<drivers::DeviceDriverVulkan::Buffer> instance_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> candidate_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> transform_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> camera_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> direct_light_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> skin_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> joint_buffers;
    std::vector<drivers::DeviceDriverVulkan::Buffer> skin_cache_headers;
    drivers::DeviceDriverVulkan::Buffer skin_verts;

    drivers::DeviceDriverVulkan::Image hiz_pyramid;
    std::vector<std::pair<uint64_t, drivers::DeviceDriverVulkan::Image>> hiz_retired;

    FrameData frame;
    const Scene* _last_scene = nullptr;
    Camera camera;
    float lod_bias = 1.0f;
    float contrast = 1.0f;
    float motion_blur = 0.0f;
    ShadowTuning shadow;
    bool dev = false;
    bool ray_tracing = true;
    bool gi_dense = false;
    bool camera_cut_pending = true;
    bool hiz_reset_pending = true;
    bool scene_skipped = false;
};

}
