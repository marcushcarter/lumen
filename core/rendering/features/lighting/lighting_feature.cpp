#include <core/rendering/features/lighting/lighting_feature.h>
#include <core/rendering/frame_data.h>
#include <core/io/embedded_resource.h>

namespace lumen {

static constexpr const char* CASCADE_IMAGES[SUN_CASCADE_COUNT] = { "SunCascade0", "SunCascade1", "SunCascade2" };

void LightingFeature::_create_lighting_pass()
{
    lighting_pass.name = "DeferredLighting";
    lighting_pass.category = PASS_CATEGORY_LIGHTING;
    lighting_pass.setup = [](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "SceneColor";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        b.create_image("SceneColor", ci);
        b.read_image("G_Depth", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_image("G_Normal", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_image("G_Albedo", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (b.graph->image_resource("G_Surface")) b.read_image("G_Surface", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (b.graph->image_resource("G_Emissive")) b.read_image("G_Emissive", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_buffer("ShadingTiles", VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->image_resource("PlayerShadow")) b.read_image("PlayerShadow", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        for (const char* name : CASCADE_IMAGES) {
            if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        for (const char* name : { "SunHeightfield0", "SunHeightfield1", "SunHeightfieldOld0", "SunHeightfieldOld1" }) {
            if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        if (b.graph->buffer_resource("SunHeightfieldInfo")) b.read_buffer("SunHeightfieldInfo", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->image_resource("SS_Guide")) {
            b.read_image("SS_Guide", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            for (const char* name : { "SS_RfFinal", "GI_Filtered", "SS_AoHistory" }) {
                if (b.graph->image_resource(name)) b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            }
        }
        if (b.graph->buffer_resource("RadianceCache") && b.graph->buffer_resource("RadianceCacheHeader")) {
            b.read_buffer("RadianceCache", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
            b.read_buffer("RadianceCacheHeader", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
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
        auto* player_shadow = cl.graph->image("PlayerShadow");
        if (!depth || !normal || !albedo || !camera || !direct_light || !tiles || !out) return;

        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress tiles_addr;
            VkDeviceAddress direct_light_addr;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t width;
            uint32_t height;
            uint32_t player_shadow_index;
            uint32_t shadow_sampler_index;
            uint32_t cascade_index[SUN_CASCADE_COUNT];
            uint32_t point_sampler_index;
            uint32_t albedo_index;
            VkDeviceAddress heightfield_info_addr;
            VkDeviceAddress cache_addr;
            uint32_t surface_index;
            uint32_t rf_index;
            uint32_t ss_guide_index;
            uint32_t gi_index;
            uint32_t emissive_index;
            uint32_t ao_index;
        } pc{};
        auto* ss_guide = cl.graph->image("SS_Guide");
        auto* rf = cl.graph->image("SS_RfFinal");
        pc.ss_guide_index = ss_guide ? ss_guide->bindless_sampled : UINT32_MAX;
        pc.rf_index = rf && ss_guide ? rf->bindless_sampled : UINT32_MAX;
        auto* ao = cl.graph->image("SS_AoHistory");
        pc.ao_index = ao && ss_guide ? ao->bindless_sampled : UINT32_MAX;
        auto* cache_header = cl.graph->buffer("RadianceCacheHeader");
        pc.cache_addr = cache_header && cl.graph->buffer("RadianceCache") ? cache_header->device_address : 0;
        auto* gi = cl.graph->image("GI_Filtered");
        pc.gi_index = gi && ss_guide && pc.cache_addr ? gi->bindless_sampled : UINT32_MAX;
        auto* surface = cl.graph->image("G_Surface");
        pc.surface_index = surface ? surface->bindless_sampled : UINT32_MAX;
        auto* emissive = cl.graph->image("G_Emissive");
        pc.emissive_index = emissive && surface ? emissive->bindless_sampled : UINT32_MAX;
        auto* heightfield_info = cl.graph->buffer("SunHeightfieldInfo");
        pc.heightfield_info_addr = heightfield_info ? heightfield_info->device_address : 0;
        for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) {
            auto* cascade = cl.graph->image(CASCADE_IMAGES[c]);
            pc.cascade_index[c] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        }
        pc.camera_addr = camera->device_address;
        pc.tiles_addr = tiles->device_address;
        pc.direct_light_addr = direct_light->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.normal_index = normal->bindless_sampled;
        pc.albedo_index = albedo->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        pc.player_shadow_index = player_shadow ? player_shadow->bindless_sampled : UINT32_MAX;
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        pc.point_sampler_index = point_sampler.bindless_sampler;

        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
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
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "SceneColor";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        b.create_image("SceneColor", ci);
        b.read_image("G_Depth", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_UNIFORM_READ_BIT);
        if (b.graph->image_resource("PlayerShadow")) b.read_image("PlayerShadow", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (b.graph->image_resource(CASCADE_IMAGES[0])) b.read_image(CASCADE_IMAGES[0], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.write_image("SceneColor", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    dev_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* camera = cl.graph->buffer("Camera");
        auto* direct_light = cl.graph->buffer("DirectLight");
        auto* out = cl.graph->image("SceneColor");
        if (!depth || !camera || !direct_light || !out) return;
        struct Push {
            VkDeviceAddress camera_addr;
            VkDeviceAddress tiles_addr;
            VkDeviceAddress direct_light_addr;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t out_slot;
            uint32_t width;
            uint32_t height;
            uint32_t player_shadow_index;
            uint32_t shadow_sampler_index;
            uint32_t cascade_index[SUN_CASCADE_COUNT];
        } pc{};
        auto* cascade = cl.graph->image(CASCADE_IMAGES[0]);
        pc.camera_addr = camera->device_address;
        pc.direct_light_addr = direct_light->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        auto* player_shadow = cl.graph->image("PlayerShadow");
        pc.player_shadow_index = player_shadow ? player_shadow->bindless_sampled : UINT32_MAX;
        pc.shadow_sampler_index = shadow_sampler.bindless_sampler;
        for (uint32_t& index : pc.cascade_index) index = UINT32_MAX;
        pc.cascade_index[0] = cascade ? cascade->bindless_sampled : UINT32_MAX;
        cl.dd->command_bind_pipeline(cl.cmd, dev_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Dev lighting", (pc.width + 7) / 8, (pc.height + 7) / 8);
    };
}

Error LightingFeature::create_resources()
{
    drivers::DeviceDriverVulkan::SamplerCreateInfo sampler_ci{};
    sampler_ci.filter = VK_FILTER_LINEAR;
    sampler_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sampler_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler_ci.compare = true;
    sampler_ci.compare_op = VK_COMPARE_OP_LESS_OR_EQUAL;
    sampler_ci.name = "player_shadow";
    shadow_sampler = ctx->dd->sampler_create(sampler_ci);
    LUMEN_ERR_FAIL_COND_V(!shadow_sampler.sampler, Error::FAILED);
    drivers::DeviceDriverVulkan::SamplerCreateInfo point_ci{};
    point_ci.filter = VK_FILTER_NEAREST;
    point_ci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    point_ci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    point_ci.name = "heightfield_point";
    point_sampler = ctx->dd->sampler_create(point_ci);
    LUMEN_ERR_FAIL_COND_V(!point_sampler.sampler, Error::FAILED);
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
    ctx->dd->sampler_free(shadow_sampler);
    ctx->dd->sampler_free(point_sampler);
}

void LightingFeature::build(RenderGraph& g)
{
    if (!ctx->frame || !ctx->frame->lit) return;
    if (ctx->frame->dev) {
        if (g.image_resource("G_Depth")) g.add(&dev_pass);
        return;
    }
    if (!g.image_resource("G_Normal")) return;
    g.add(&lighting_pass);
}

}
