#pragma once
#include <core/rendering/features/feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/scene_gpu.h>
#include <array>
#include <string>
#include <vector>

namespace lumen {

struct SunShadowFeature : Feature
{
    static constexpr uint32_t GROUP_SIZE = 64;
    static constexpr uint32_t CASCADE_KINDS = 4;
    static constexpr uint32_t CASCADE_KIND_MIXED = 3;
    static constexpr uint32_t CASCADE_HEADER_WORDS = 50;
    static constexpr VkDeviceSize CASCADE_HEADER_SIZE = CASCADE_HEADER_WORDS * sizeof(uint32_t);
    static constexpr VkDeviceSize CASCADE_LIST_SIZE = CASCADE_HEADER_SIZE + (VkDeviceSize)SUN_CASCADE_MAX_CLUSTERS * sizeof(uvec2);
    static constexpr VkDeviceSize CASCADE_SPILL_SIZE = (VkDeviceSize)CASCADE_KINDS * SUN_CASCADE_MAX_CLUSTERS * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_DRAW_STRIDE = 5 * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_SPILL_DRAW_OFFSET = 20 * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_SPILL_DRAW_STRIDE = 4 * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_COMPACT_DISPATCH_OFFSET = 36 * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_CAPACITY_WORD = 40;
    static constexpr uint32_t CASCADE_FEEDBACK_OFFSET = 41 * sizeof(uint32_t);
    static constexpr uint32_t CASCADE_FEEDBACK_WORDS = 2 * CASCADE_KINDS;
    static constexpr uint32_t CASCADE_KIND_INITIAL[CASCADE_KINDS] = { 256u * 1024, 64u * 1024, 64u * 1024, 16u * 1024 };
    static constexpr uint32_t CASCADE_KIND_GRANULE = 16u * 1024;
    static constexpr uint32_t CASCADE_KIND_MAX = 8u * 1024 * 1024;
    static constexpr uint32_t CASCADE_SHRINK_FRAMES = 300;
    static constexpr float CASCADE_MASK_MIP_BIAS[SUN_CASCADE_COUNT] = { 0.0f, 0.0f, 1.0f, 2.0f, 3.0f, 0.0f };
    static constexpr uint32_t CASCADE_DISPATCH_MAX = 65535;

    struct CascadeWork {
        drivers::DeviceDriverVulkan::Buffer buffer;
        VkDeviceSize capacity = 0;
    };

    struct CascadeFeedback {
        drivers::DeviceDriverVulkan::Buffer buffer;
        bool written = false;
    };

    enum CascadeName { NAME_LIST, NAME_WORK, NAME_IMAGE, NAME_INDICES, NAME_MATERIALS, NAME_SPILL, NAME_FEEDBACK, NAME_COUNT };

    std::vector<std::array<CascadeWork, SUN_CASCADE_COUNT>> cascade_work;
    uint32_t cascade_work_count[SUN_CASCADE_COUNT] = {};
    uint32_t cascade_capacity[SUN_CASCADE_COUNT][CASCADE_KINDS] = {};
    uint32_t cascade_low_frames[SUN_CASCADE_COUNT][CASCADE_KINDS] = {};
    uint32_t cascade_demand[SUN_CASCADE_COUNT][CASCADE_KINDS] = {};
    uint32_t cascade_spilled[SUN_CASCADE_COUNT][CASCADE_KINDS] = {};
    std::vector<std::array<CascadeFeedback, SUN_CASCADE_COUNT>> cascade_feedback;
    std::vector<CascadeFeedback> depth_feedback;
    std::string cascade_names[SUN_CASCADE_COUNT][NAME_COUNT];
    drivers::DeviceDriverVulkan::Image cascade_images[SUN_CASCADE_COUNT];
    bool cascade_terrain[SUN_CASCADE_COUNT] = {};
    bool cascade_clusters[SUN_CASCADE_COUNT] = {};
    uint64_t static_version = UINT64_MAX;
    uint64_t terrain_signature = UINT64_MAX;
    std::vector<uvec2> work_scratch;
    std::vector<uint32_t> cull_scratch;

    RenderGraph::Pass cascade_reset_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_select_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_dispatch_args_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_compact_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_draw_args_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_feedback_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass cascade_draw_pass[SUN_CASCADE_COUNT];
    RenderGraph::Pass receiver_clear_pass;
    RenderGraph::Pass receiver_mask_pass;
    RenderGraph::Pass receiver_pyramid_pass;
    RenderGraph::Pass depth_feedback_pass;
    RenderGraph::Pass maps_pass;
    drivers::DeviceDriverVulkan::Pipeline cascade_select_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_args_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_compact_pipe;
    drivers::DeviceDriverVulkan::Pipeline receiver_mask_pipe;
    drivers::DeviceDriverVulkan::Pipeline receiver_pyramid_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_opaque_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_masked_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_two_sided_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_mixed_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_spill_opaque_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_spill_two_sided_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_spill_masked_pipe;
    drivers::DeviceDriverVulkan::Pipeline cascade_terrain_pipe;
    drivers::DeviceDriverVulkan::Sampler material_sampler;
    drivers::DeviceDriverVulkan::Sampler shadow_sampler;

    static void read(RenderGraph::Builder& b, VkPipelineStageFlags2 p_stage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT);
    static VkDeviceAddress address(RenderGraph::CommandList& cl);

    void _create_cascade_passes(uint32_t p_cascade);
    void _create_receiver_passes();
    void _create_maps_pass();
    void _cascade_casters(uint32_t p_cascade);
    bool _cascade_upload(uint32_t p_cascade);
    void _cascade_capacity_update(uint32_t p_cascade);
    void _cascade_bases(uint32_t p_cascade, uint32_t* r_base) const;
    VkDeviceSize _cascade_index_size(uint32_t p_cascade) const;
    VkDeviceSize _cascade_material_size(uint32_t p_cascade) const;
    Error _create_cascade_image(uint32_t p_cascade, uint32_t p_size);
    void _resize_cascades();
    void _invalidate_static();

    Error create_resources() override;
    Error create_pipelines() override;
    void destroy_resources() override;
    void build(RenderGraph& g) override;
};

}
