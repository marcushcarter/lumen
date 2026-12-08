#include <core/rendering/features/lighting/sdf_view_feature.h>
#include <core/rendering/features/lighting/global_sdf_feature.h>
#include <core/rendering/frame_data.h>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

Error SdfViewFeature::create_resources()
{
    trace_pass.name = "SdfView";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "SDF_View";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        b.create_image("SDF_View", ci);
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("Geometry", COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("GlobalSdf", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        GlobalSdfFeature::read_levels(b);
        if (b.graph->buffer_resource("Terrain") && b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("TerrainHeights", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        b.write_image("SDF_View", VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* out = cl.graph->image("SDF_View");
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* geometry = cl.graph->buffer("Geometry");
        auto* global = cl.graph->buffer("GlobalSdf");
        auto* terrain = cl.graph->buffer("Terrain");
        if (!out || !camera || !light || !geometry || !global || !sdf || !pipe.pipeline) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress sdf;
            VkDeviceAddress info;
            VkDeviceAddress geometry;
            VkDeviceAddress terrain;
            uint32_t out_slot;
            uint32_t sampler_index;
            uint32_t size;
        } pc{ camera->device_address, light->device_address, global->device_address, sdf->info_address(), geometry->device_address, terrain && cl.graph->buffer("TerrainHeights") ? terrain->device_address : 0, out->bindless_storage, cl.dd->default_sampler.bindless_sampler, out->extent.width | (out->extent.height << 16) };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("SDF view", (out->extent.width + 7) / 8, (out->extent.height + 7) / 8);
    };
    return Error::OK;
}

Error SdfViewFeature::create_pipelines()
{
    pipe = _compute_pipeline(L"SHADERS_SDF_SDF_VIEW_COMP", "sdf/sdf_view.comp");
    return Error::OK;
}

void SdfViewFeature::destroy_resources()
{
    ctx->dd->pipeline_free(pipe);
    pipe = {};
}

void SdfViewFeature::build(RenderGraph& g)
{
    const FrameData* f = ctx->frame;
    if (!f || f->sdf_view != SDF_VIEW_RAYMARCH || !sdf || !sdf->active || g.width == 0 || g.height == 0) return;
    g.add(&trace_pass);
}

}
