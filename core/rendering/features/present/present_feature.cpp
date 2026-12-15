#include <core/rendering/features/present/present_feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <core/rendering/features/post/post_process_feature.h>
#include <core/io/embedded_resource.h>

namespace lumen {

Error PresentFeature::create_resources()
{
    present_pass.name = "Blit";
    present_pass.category = PASS_CATEGORY_PRESENT;
    present_pass.setup = [this](RenderGraph::Builder& b) {
        _read = source && b.graph->image_resource(source) ? source : "DisplayColor";
        b.color_attachment("Backbuffer", VK_ATTACHMENT_LOAD_OP_CLEAR, { { 0.1f, 0.1f, 0.1f, 1.0f } });
        b.read_image(_read, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    };
    present_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* bb = cl.graph->image("Backbuffer");
        auto* out_color = cl.graph->image(_read);

        if (!bb || !out_color) return;

        struct Push{
            uint32_t src_id;
            uint32_t sampler_id;
            uint32_t encode;
        } pc;
        pc.src_id = out_color->bindless_sampled;
        pc.sampler_id = cl.dd->default_sampler.bindless_sampler;
        const VkFormat f = bb->format;
        const bool hw_srgb = f == VK_FORMAT_B8G8R8A8_SRGB || f == VK_FORMAT_R8G8B8A8_SRGB || f == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
        pc.encode = cl.dd->swapchain.color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 2u : (hw_srgb ? 0u : 1u);

        cl.dd->command_render_set_viewport(cl.cmd, {{{0,0},bb->extent}});
        cl.dd->command_render_set_scissor(cl.cmd, {{{0,0},bb->extent}});
        cl.dd->command_bind_pipeline(cl.cmd, blit_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.draw("blit", 3);
    };

    return Error::OK;
};

Error PresentFeature::create_pipelines()
{
    _create_blit_pipeline();
    return Error::OK;
}

void PresentFeature::_create_blit_pipeline()
{
    VkRenderPass rp = ctx->graph->acquire_render_pass(present_pass);
    blit_format = ctx->dd->swapchain.format;
    EmbeddedResource::Blob vs_blob = EmbeddedResource::load(L"SHADERS_PRESENT_BLIT_VERT");
    EmbeddedResource::Blob fs_blob = EmbeddedResource::load(L"SHADERS_PRESENT_BLIT_FRAG");
    VkShaderModule vs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::VERTEX, .glsl = (const char*)vs_blob.data, .glsl_size = vs_blob.size, .name = "present/blit.vert" });
    VkShaderModule fs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::FRAGMENT, .glsl = (const char*)fs_blob.data, .glsl_size = fs_blob.size, .name = "present/blit.frag" });
    drivers::DeviceDriverVulkan::GraphicsPipelineCreateInfo pipeline_ci{};
    pipeline_ci.vertex_shader = vs;
    pipeline_ci.fragment_shader = fs;
    pipeline_ci.render_pass = rp;
    pipeline_ci.cull_mode = VK_CULL_MODE_NONE;
    pipeline_ci.name = "present/blit";
    blit_pipe = ctx->dd->graphics_pipeline_create(pipeline_ci);
    ctx->dd->shader_free(vs);
    ctx->dd->shader_free(fs);
}

void PresentFeature::destroy_resources()
{
    ctx->dd->pipeline_free(blit_pipe);
    blit_pipe = {};
    for (auto& r : retired) ctx->dd->pipeline_free(r.second);
    retired.clear();
}

void PresentFeature::build(RenderGraph& g)
{
    for (size_t i = 0; i < retired.size();) {
        if (g.epoch >= retired[i].first + g.frame_count) {
            ctx->dd->pipeline_free(retired[i].second);
            retired[i] = retired.back();
            retired.pop_back();
        } else {
            ++i;
        }
    }
    if (!enabled) return;
    if (blit_format != ctx->dd->swapchain.format) {
        retired.emplace_back(g.epoch, blit_pipe);
        blit_pipe = {};
        _create_blit_pipeline();
    }
    g.add(&present_pass);
};

}
