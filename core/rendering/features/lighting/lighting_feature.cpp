#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/features/lighting/specular_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/io/embedded_resource.h>

namespace lumen {

struct LightingPush {
    VkDeviceAddress camera_addr;
    VkDeviceAddress tiles_addr;
    VkDeviceAddress direct_light_addr;
    uint32_t depth_index;
    uint32_t normal_index;
    uint32_t out_slot;
    uint32_t width;
    uint32_t height;
    uint32_t reflections;
    VkDeviceAddress shadows_addr;
    uint32_t frame;
    uint32_t contact;
    uint32_t albedo_index;
    uint32_t surface_index;
    uint32_t emissive_index;
    uint32_t diffuse_index;
    uint32_t specular_index;
    uint32_t guide_index;
    uint32_t diffuse_guide_index;
};
static_assert(sizeof(LightingPush) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);

static void _read_compute(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _create_scene_color(RenderGraph::Builder& b)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = "SceneColor";
    ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    b.create_image("SceneColor", ci);
}

void LightingFeature::_create_lighting_pass()
{
    lighting_pass.name = "DeferredLighting";
    lighting_pass.category = PASS_CATEGORY_LIGHTING;
    lighting_pass.setup = [](RenderGraph::Builder& b) {
        if (!b.graph->image_resource("SceneColor")) _create_scene_color(b);
        for (const char* name : { "G_Depth", "G_Normal", "G_Albedo" }) _read_compute(b, name);
        for (const char* name : { "G_Surface", "G_Emissive" }) {
            if (b.graph->image_resource(name)) _read_compute(b, name);
        }
        b.read_buffer("ShadingTiles", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        SunShadowFeature::read(b);
        if (b.graph->image_resource(DiffuseGIFeature::OUTPUT_NAME) && b.graph->image_resource(DiffuseGIFeature::GUIDE_NAMES[0])) {
            _read_compute(b, DiffuseGIFeature::OUTPUT_NAME);
            _read_compute(b, DiffuseGIFeature::GUIDE_NAMES[0]);
            _read_compute(b, DiffuseGIFeature::HALF_GUIDE_NAMES[0]);
            if (b.graph->image_resource(SpecularGIFeature::HISTORY_NAMES[0])) _read_compute(b, SpecularGIFeature::HISTORY_NAMES[0]);
        }
        b.write_image("SceneColor", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    lighting_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* albedo = cl.graph->image("G_Albedo");
        auto* camera = cl.graph->buffer("Camera");
        auto* direct_light = cl.graph->buffer("DirectLight");
        auto* tiles = cl.graph->buffer("ShadingTiles");
        auto* out = cl.graph->image("SceneColor");
        if (!depth || !normal || !albedo || !camera || !direct_light || !tiles || !out) return;
        LightingPush pc{};
        auto* guide_img = cl.graph->image_resource(DiffuseGIFeature::GUIDE_NAMES[0]) ? cl.graph->image(DiffuseGIFeature::GUIDE_NAMES[0]) : nullptr;
        auto* diffuse_guide = guide_img && cl.graph->image_resource(DiffuseGIFeature::HALF_GUIDE_NAMES[0]) ? cl.graph->image(DiffuseGIFeature::HALF_GUIDE_NAMES[0]) : nullptr;
        auto* diffuse_img = diffuse_guide && cl.graph->image_resource(DiffuseGIFeature::OUTPUT_NAME) ? cl.graph->image(DiffuseGIFeature::OUTPUT_NAME) : nullptr;
        auto* specular_img = diffuse_img && cl.graph->image_resource(SpecularGIFeature::HISTORY_NAMES[0]) ? cl.graph->image(SpecularGIFeature::HISTORY_NAMES[0]) : nullptr;
        pc.guide_index = guide_img ? guide_img->bindless_sampled : UINT32_MAX;
        pc.diffuse_index = diffuse_img ? diffuse_img->bindless_sampled : UINT32_MAX;
        pc.diffuse_guide_index = diffuse_guide ? diffuse_guide->bindless_sampled : UINT32_MAX;
        pc.specular_index = specular_img ? specular_img->bindless_sampled : UINT32_MAX;
        auto* surface = cl.graph->image("G_Surface");
        pc.surface_index = surface ? surface->bindless_sampled : UINT32_MAX;
        auto* emissive = cl.graph->image("G_Emissive");
        pc.emissive_index = emissive && surface ? emissive->bindless_sampled : UINT32_MAX;
        pc.camera_addr = camera->device_address;
        pc.tiles_addr = tiles->device_address;
        pc.direct_light_addr = direct_light->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.albedo_index = albedo->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        pc.shadows_addr = SunShadowFeature::address(cl);
        pc.frame = frame;
        pc.contact = ctx->frame->sun_contact ? 1u : 0u;
        pc.reflections = ctx->frame->reflections ? 1u : 0u;
        static const char* NAMES[SHADING_TILE_TYPES] = { "Deferred lighting (sky)", "Deferred lighting (lit)", "Deferred lighting (mixed)" };
        for (uint32_t t = 0; t < SHADING_TILE_TYPES; t++) {
            cl.dd->command_bind_pipeline(cl.cmd, lighting_pipes[t]);
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch_indirect(NAMES[t], *tiles, t * SHADING_TILES_ARGS_STRIDE);
        }
    };
}

void LightingFeature::_create_dev_pass()
{
    dev_pass.name = "DevLighting";
    dev_pass.category = PASS_CATEGORY_LIGHTING;
    dev_pass.setup = [](RenderGraph::Builder& b) {
        _create_scene_color(b);
        _read_compute(b, "G_Depth");
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        SunShadowFeature::read(b);
        b.write_image("SceneColor", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    dev_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* camera = cl.graph->buffer("Camera");
        auto* direct_light = cl.graph->buffer("DirectLight");
        auto* out = cl.graph->image("SceneColor");
        if (!depth || !camera || !direct_light || !out) return;
        LightingPush pc{};
        pc.camera_addr = camera->device_address;
        pc.direct_light_addr = direct_light->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        pc.shadows_addr = SunShadowFeature::address(cl);
        pc.frame = frame;
        cl.dd->command_bind_pipeline(cl.cmd, dev_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Dev lighting", (pc.width + 7) / 8, (pc.height + 7) / 8);
    };
}

Error LightingFeature::create_resources()
{
    _create_lighting_pass();
    _create_dev_pass();
    return Error::OK;
}

Error LightingFeature::create_pipelines()
{
    static const char* NAMES[SHADING_TILE_TYPES] = { "lighting/deferred_lighting (sky)", "lighting/deferred_lighting (lit)", "lighting/deferred_lighting (mixed)" };
    EmbeddedResource::Blob blob = EmbeddedResource::load(L"SHADERS_LIGHTING_DEFERRED_LIGHTING_COMP");
    VkShaderModule cs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::COMPUTE, .glsl = (const char*)blob.data, .glsl_size = blob.size, .name = "lighting/deferred_lighting.comp" });
    const VkSpecializationMapEntry entries[2] = { { 0, 0, sizeof(uint32_t) }, { 1, sizeof(uint32_t), sizeof(VkBool32) } };
    for (uint32_t t = 0; t < SHADING_TILE_TYPES; t++) {
        const uint32_t data[2] = { t, VK_FALSE };
        const VkSpecializationInfo spec{ 2, entries, sizeof(data), data };
        lighting_pipes[t] = ctx->dd->compute_pipeline_create({ .compute_shader = cs, .name = NAMES[t], .specialization = &spec });
    }
    const uint32_t dev_data[2] = { SHADING_TILE_MIXED, VK_TRUE };
    const VkSpecializationInfo dev_spec{ 2, entries, sizeof(dev_data), dev_data };
    dev_pipe = ctx->dd->compute_pipeline_create({ .compute_shader = cs, .name = "lighting/deferred_lighting (dev)", .specialization = &dev_spec });
    ctx->dd->shader_free(cs);
    return Error::OK;
}

void LightingFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline& p : lighting_pipes) {
        ctx->dd->pipeline_free(p);
        p = {};
    }
    ctx->dd->pipeline_free(dev_pipe);
    dev_pipe = {};
}

void LightingFeature::build(RenderGraph& g)
{
    if (!ctx->frame || !ctx->frame->lit) return;
    frame++;
    if (ctx->frame->dev) {
        if (g.image_resource("G_Depth")) g.add(&dev_pass);
        return;
    }
    if (!g.image_resource("G_Normal")) return;
    g.add(&lighting_pass);

}

}
