#include <core/rendering/features/present/imgui_feature.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <drivers/imgui/imgui_driver.h>
#include <core/rendering/render_graph.h>
#include <core/io/embedded_resource.h>
#include <core/base/error.h>
#include <imgui.h>
#include <cstddef>

namespace lumen {

static bool _hdr_swapchain(const drivers::DeviceDriverVulkan* p_dd)
{
    return p_dd->swapchain.color_space == VK_COLOR_SPACE_HDR10_ST2084_EXT;
}

const char* ImGuiFeature::viewport_image(RenderGraph& g) const
{
    if (viewport && g.image_resource(viewport)) return viewport;
    if (viewport_fallback && g.image_resource(viewport_fallback)) return viewport_fallback;
    return nullptr;
}

void ImGuiFeature::_create_hdr_pipeline()
{
    VkDevice device = ctx->dd->device;
    if (!hdr_set_layout) {
        VkDescriptorSetLayoutBinding binding{};
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo set_ci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        set_ci.bindingCount = 1;
        set_ci.pBindings = &binding;
        if (vkCreateDescriptorSetLayout(device, &set_ci, nullptr, &hdr_set_layout) != VK_SUCCESS) return;
        VkPushConstantRange push{ VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(float) * 4 };
        VkPipelineLayoutCreateInfo layout_ci{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        layout_ci.setLayoutCount = 1;
        layout_ci.pSetLayouts = &hdr_set_layout;
        layout_ci.pushConstantRangeCount = 1;
        layout_ci.pPushConstantRanges = &push;
        if (vkCreatePipelineLayout(device, &layout_ci, nullptr, &hdr_layout) != VK_SUCCESS) return;
    }

    VkRenderPass rp = ctx->graph->acquire_render_pass(ui_pass);
    hdr_format = ctx->dd->swapchain.format;
    EmbeddedResource::Blob vs_blob = EmbeddedResource::load(L"SHADERS_PRESENT_IMGUI_HDR_VERT");
    EmbeddedResource::Blob fs_blob = EmbeddedResource::load(L"SHADERS_PRESENT_IMGUI_HDR_FRAG");
    VkShaderModule vs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::VERTEX, .glsl = (const char*)vs_blob.data, .glsl_size = vs_blob.size, .name = "present/imgui_hdr.vert" });
    VkShaderModule fs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::FRAGMENT, .glsl = (const char*)fs_blob.data, .glsl_size = fs_blob.size, .name = "present/imgui_hdr.frag" });
    if (!vs || !fs || !rp) {
        if (vs) ctx->dd->shader_free(vs);
        if (fs) ctx->dd->shader_free(fs);
        return;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main" };
    stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main" };

    VkVertexInputBindingDescription binding{ 0, sizeof(ImDrawVert), VK_VERTEX_INPUT_RATE_VERTEX };
    VkVertexInputAttributeDescription attributes[3]{
        { 0, 0, VK_FORMAT_R32G32_SFLOAT, (uint32_t)offsetof(ImDrawVert, pos) },
        { 1, 0, VK_FORMAT_R32G32_SFLOAT, (uint32_t)offsetof(ImDrawVert, uv) },
        { 2, 0, VK_FORMAT_R8G8B8A8_UNORM, (uint32_t)offsetof(ImDrawVert, col) },
    };
    VkPipelineVertexInputStateCreateInfo vertex_ci{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vertex_ci.vertexBindingDescriptionCount = 1;
    vertex_ci.pVertexBindingDescriptions = &binding;
    vertex_ci.vertexAttributeDescriptionCount = 3;
    vertex_ci.pVertexAttributeDescriptions = attributes;

    VkPipelineInputAssemblyStateCreateInfo assembly_ci{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assembly_ci.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport_ci{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    viewport_ci.viewportCount = 1;
    viewport_ci.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster_ci{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster_ci.polygonMode = VK_POLYGON_MODE_FILL;
    raster_ci.cullMode = VK_CULL_MODE_NONE;
    raster_ci.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster_ci.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms_ci{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms_ci.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend_ci{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    blend_ci.attachmentCount = 1;
    blend_ci.pAttachments = &blend;
    VkPipelineDepthStencilStateCreateInfo depth_ci{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    const VkDynamicState dynamic[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic_ci{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamic_ci.dynamicStateCount = 2;
    dynamic_ci.pDynamicStates = dynamic;

    VkGraphicsPipelineCreateInfo pipeline_ci{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    pipeline_ci.stageCount = 2;
    pipeline_ci.pStages = stages;
    pipeline_ci.pVertexInputState = &vertex_ci;
    pipeline_ci.pInputAssemblyState = &assembly_ci;
    pipeline_ci.pViewportState = &viewport_ci;
    pipeline_ci.pRasterizationState = &raster_ci;
    pipeline_ci.pMultisampleState = &ms_ci;
    pipeline_ci.pDepthStencilState = &depth_ci;
    pipeline_ci.pColorBlendState = &blend_ci;
    pipeline_ci.pDynamicState = &dynamic_ci;
    pipeline_ci.layout = hdr_layout;
    pipeline_ci.renderPass = rp;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipeline_ci, nullptr, &hdr_pipe) != VK_SUCCESS) {
        hdr_pipe = VK_NULL_HANDLE;
        log_write("ImGui: HDR pipeline creation failed.");
    }
    ctx->dd->shader_free(vs);
    ctx->dd->shader_free(fs);
}

Error ImGuiFeature::create_resources()
{
    ui_pass.name = "ImGui_UI";
    ui_pass.category = PASS_CATEGORY_UI;
    ui_pass.setup = [this](RenderGraph::Builder& b) {
        b.color_attachment("Backbuffer", overlay ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR, { { 0.1f, 0.1f, 0.1f, 1.0f } });
        if (const char* image = viewport_image(*b.graph)) b.read_image(image, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    };
    ui_pass.execute = [this](RenderGraph::CommandList& cl) {
        ctx->imgui->record_commands(cl.cmd, _hdr_swapchain(cl.dd) ? hdr_pipe : VK_NULL_HANDLE);
    };

    return Error::OK;
};

void ImGuiFeature::destroy_resources()
{
    VkDevice device = ctx->dd->device;
    for (auto& r : retired) vkDestroyPipeline(device, r.second, nullptr);
    retired.clear();
    if (hdr_pipe) vkDestroyPipeline(device, hdr_pipe, nullptr);
    if (hdr_layout) vkDestroyPipelineLayout(device, hdr_layout, nullptr);
    if (hdr_set_layout) vkDestroyDescriptorSetLayout(device, hdr_set_layout, nullptr);
    hdr_pipe = VK_NULL_HANDLE;
    hdr_layout = VK_NULL_HANDLE;
    hdr_set_layout = VK_NULL_HANDLE;
    hdr_format = VK_FORMAT_UNDEFINED;
}

void ImGuiFeature::build(RenderGraph& g)
{
    for (size_t i = 0; i < retired.size();) {
        if (g.epoch >= retired[i].first + g.frame_count) {
            vkDestroyPipeline(ctx->dd->device, retired[i].second, nullptr);
            retired[i] = retired.back();
            retired.pop_back();
        } else {
            ++i;
        }
    }
    if (!enabled) return;
    if (_hdr_swapchain(ctx->dd) && hdr_format != ctx->dd->swapchain.format) {
        if (hdr_pipe) retired.emplace_back(g.epoch, hdr_pipe);
        hdr_pipe = VK_NULL_HANDLE;
        _create_hdr_pipeline();
    }
    if (_hdr_swapchain(ctx->dd) && !hdr_pipe) return;
    g.add(&ui_pass);
};

}
