#include <core/rendering/features/lighting/atmosphere_feature.h>
#include <core/rendering/frame_data.h>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr VkAccessFlags2 SHADER_READ = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
static constexpr VkAccessFlags2 SHADER_WRITE = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

enum Stage : uint32_t {
    STAGE_TRANSMITTANCE,
    STAGE_MULTI_SCATTER,
    STAGE_SKY_VIEW,
    STAGE_AERIAL,
    STAGE_AMBIENT,
    STAGE_SPECULAR,
};

void AtmosphereFeature::_barrier(RenderGraph::CommandList& cl, VkPipelineStageFlags2 p_src_stage, VkAccessFlags2 p_src_access, VkPipelineStageFlags2 p_dst_stage, VkAccessFlags2 p_dst_access)
{
    VkMemoryBarrier2 mb{ VK_STRUCTURE_TYPE_MEMORY_BARRIER_2 };
    mb.srcStageMask = p_src_stage;
    mb.srcAccessMask = p_src_access;
    mb.dstStageMask = p_dst_stage;
    mb.dstAccessMask = p_dst_access;
    VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
    dep.memoryBarrierCount = 1;
    dep.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cl.cmd, &dep);
}

void AtmosphereFeature::_create_pass()
{
    pass.name = "Atmosphere";
    pass.category = PASS_CATEGORY_LIGHTING;
    pass.never_cull = true;
    pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    };
    pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!camera || !light) return;

        if (!initialized) {
            VkImageMemoryBarrier2 barriers[LUT_COUNT]{};
            for (uint32_t i = 0; i < LUT_COUNT; i++) {
                VkImageMemoryBarrier2& ib = barriers[i];
                ib.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
                ib.srcStageMask = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
                ib.dstStageMask = COMPUTE;
                ib.dstAccessMask = SHADER_WRITE;
                ib.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
                ib.newLayout = VK_IMAGE_LAYOUT_GENERAL;
                ib.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                ib.image = luts[i].image;
                ib.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1 };
            }
            VkDependencyInfo dep{ VK_STRUCTURE_TYPE_DEPENDENCY_INFO };
            dep.imageMemoryBarrierCount = LUT_COUNT;
            dep.pImageMemoryBarriers = barriers;
            vkCmdPipelineBarrier2(cl.cmd, &dep);
            initialized = true;
        } else {
            _barrier(cl, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0, COMPUTE, SHADER_WRITE);
        }

        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            uint32_t stage;
            uint32_t out_slot;
            uint32_t transmittance_index;
            uint32_t multi_scatter_index;
            uint32_t sky_view_index;
            uint32_t sampler_index;
            uint32_t mip;
        } pc{};
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.transmittance_index = luts[LUT_TRANSMITTANCE].bindless_sampled;
        pc.multi_scatter_index = luts[LUT_MULTI_SCATTER].bindless_sampled;
        pc.sky_view_index = luts[LUT_SKY_VIEW].bindless_sampled;
        pc.sampler_index = sampler.bindless_sampler;

        const auto run = [&](uint32_t p_stage, Lut p_lut, const char* p_name, uint32_t p_x, uint32_t p_y, uint32_t p_z) {
            pc.stage = p_stage;
            pc.out_slot = luts[p_lut].bindless_storage;
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(p_name, p_x, p_y, p_z);
        };
        const auto groups = [](uint32_t p_size) { return (p_size + 7) / 8; };

        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        run(STAGE_TRANSMITTANCE, LUT_TRANSMITTANCE, "Transmittance", groups(LUT_EXTENTS[LUT_TRANSMITTANCE].width), groups(LUT_EXTENTS[LUT_TRANSMITTANCE].height), 1);
        _barrier(cl, COMPUTE, SHADER_WRITE, COMPUTE, SHADER_READ);
        run(STAGE_MULTI_SCATTER, LUT_MULTI_SCATTER, "Multi Scatter", LUT_EXTENTS[LUT_MULTI_SCATTER].width, LUT_EXTENTS[LUT_MULTI_SCATTER].height, 1);
        _barrier(cl, COMPUTE, SHADER_WRITE, COMPUTE, SHADER_READ);
        run(STAGE_SKY_VIEW, LUT_SKY_VIEW, "Sky View", groups(LUT_EXTENTS[LUT_SKY_VIEW].width), groups(LUT_EXTENTS[LUT_SKY_VIEW].height), 1);
        run(STAGE_AERIAL, LUT_AERIAL, "Aerial Perspective", groups(LUT_EXTENTS[LUT_AERIAL].width), groups(LUT_EXTENTS[LUT_AERIAL].height), AERIAL_DEPTH);
        _barrier(cl, COMPUTE, SHADER_WRITE, COMPUTE, SHADER_READ);
        run(STAGE_AMBIENT, LUT_AMBIENT, "Sky Ambient", 1, 1, 1);
        for (uint32_t m = 0; m < SPECULAR_MIPS; m++) {
            const uint32_t size = LUT_EXTENTS[LUT_SKY_SPECULAR].width >> m;
            pc.stage = STAGE_SPECULAR;
            pc.mip = m;
            pc.out_slot = m < luts[LUT_SKY_SPECULAR].mip_storage_slots.size() ? luts[LUT_SKY_SPECULAR].mip_storage_slots[m] : luts[LUT_SKY_SPECULAR].bindless_storage;
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch("Sky Specular", groups(size), groups(size), 1);
        }
        _barrier(cl, COMPUTE, SHADER_WRITE, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, SHADER_READ);
    };
}

void AtmosphereFeature::_publish(bool p_active)
{
    DirectLight& light = ctx->frame->direct_light;
    light.sky_sampler = p_active ? sampler.bindless_sampler : UINT32_MAX;
    light.transmittance_lut = p_active ? luts[LUT_TRANSMITTANCE].bindless_sampled : UINT32_MAX;
    light.multi_scatter_lut = p_active ? luts[LUT_MULTI_SCATTER].bindless_sampled : UINT32_MAX;
    light.sky_view_lut = p_active ? luts[LUT_SKY_VIEW].bindless_sampled : UINT32_MAX;
    light.aerial_lut = p_active ? luts[LUT_AERIAL].bindless_sampled : UINT32_MAX;
    light.ambient_lut = p_active ? luts[LUT_AMBIENT].bindless_sampled : UINT32_MAX;
    light.sky_specular_lut = p_active ? luts[LUT_SKY_SPECULAR].bindless_sampled : UINT32_MAX;
}

Error AtmosphereFeature::create_resources()
{
    using enum Error;
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.name = "atmosphere";
    sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(sampler.bindless_sampler == UINT32_MAX, FAILED);

    static constexpr const char* NAMES[LUT_COUNT] = { "atmosphere_transmittance", "atmosphere_multi_scatter", "atmosphere_sky_view", "atmosphere_aerial", "atmosphere_ambient", "atmosphere_sky_specular" };
    for (uint32_t i = 0; i < LUT_COUNT; i++) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.format = i == LUT_SKY_VIEW || i == LUT_AERIAL || i == LUT_AMBIENT ? VK_FORMAT_R32G32B32A32_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = LUT_EXTENTS[i].width;
        ci.fixed_height = LUT_EXTENTS[i].height;
        ci.depth = i == LUT_AERIAL ? AERIAL_DEPTH : 1;
        ci.mip_levels = i == LUT_SKY_SPECULAR ? SPECULAR_MIPS : 1;
        ci.name = NAMES[i];
        luts[i] = ctx->dd->image_create_dedicated(ci, LUT_EXTENTS[i]);
        LUMEN_ERR_FAIL_COND_V(!luts[i].image, FAILED);
    }
    initialized = false;
    _create_pass();
    return OK;
}

Error AtmosphereFeature::create_pipelines()
{
    pipe = _compute_pipeline(L"SHADERS_LIGHTING_ATMOSPHERE_LUTS_COMP", "lighting/atmosphere_luts.comp");
    return Error::OK;
}

void AtmosphereFeature::destroy_resources()
{
    ctx->dd->pipeline_free(pipe);
    for (drivers::DeviceDriverVulkan::Image& lut : luts) ctx->dd->image_free(lut);
    ctx->dd->sampler_free(sampler);
    initialized = false;
}

void AtmosphereFeature::build(RenderGraph& g)
{
    const FrameData* f = ctx->frame;
    const bool active = enabled && f && !f->dev && f->lit && pipe.pipeline && luts[LUT_AMBIENT].image;
    if (f) _publish(active);
    if (!active) return;
    g.add(&pass);
}

}
