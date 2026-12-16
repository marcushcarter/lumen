#include <core/rendering/features/lighting/specular_gi_feature.h>
#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

void SpecularGIFeature::_create_passes()
{
    trace_pass.name = "SpecularGITrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(SAMPLE_NAME, gi_tile_image(SAMPLE_NAME, b.graph->width, b.graph->height));
        for (const char* name : { "G_Depth", "G_Normal", "G_Surface", "G_Motion", "G_SpecMask", DiffuseGIFeature::COLOR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, SAMPLE_NAME);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(DiffuseGIFeature::COLOR_NAME);
        auto* mask = cl.graph->image("G_SpecMask");
        auto* out = cl.graph->image(SAMPLE_NAME);
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!depth || !normal || !surface || !motion || !color || !mask || !out || !camera || !light) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            float color_scale;
            uint32_t mask_index;
        } pc{ camera->device_address, light->device_address, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, motion->bindless_sampled, diffuse->color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame + FRAME_OFFSET, cl.graph->width, cl.graph->height, diffuse->color_scale, mask->bindless_sampled };
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Specular GI trace", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    reconstruct_pass.name = "SpecularGIReconstruct";
    reconstruct_pass.category = PASS_CATEGORY_GI;
    reconstruct_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(CURRENT_NAME, gi_image(CURRENT_NAME));
        for (const char* name : { "G_Depth", "G_Normal", "G_Surface", "G_SpecMask", SAMPLE_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, CURRENT_NAME);
    };
    reconstruct_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* sample = cl.graph->image(SAMPLE_NAME);
        auto* mask = cl.graph->image("G_SpecMask");
        auto* out = cl.graph->image(CURRENT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !surface || !sample || !mask || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t surface_index;
            uint32_t guide_slot;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t mask_index;
            uint32_t near_index;
        } pc{ camera->device_address, sample->bindless_sampled, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, UINT32_MAX, out->bindless_storage, frame + FRAME_OFFSET, cl.graph->width, cl.graph->height, mask->bindless_sampled, UINT32_MAX };
        cl.dd->command_bind_pipeline(cl.cmd, reconstruct_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Specular GI reconstruct", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    temporal_pass.name = "SpecularGITemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { CURRENT_NAME, DiffuseGIFeature::GUIDE_NAMES[0], DiffuseGIFeature::GUIDE_NAMES[1], HISTORY_NAMES[1], "G_Motion", "G_Surface" }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, HISTORY_NAMES[0]);
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* sample = cl.graph->image(CURRENT_NAME);
        auto* guide_img = cl.graph->image(DiffuseGIFeature::GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(DiffuseGIFeature::GUIDE_NAMES[1]);
        auto* prev_history = cl.graph->image(HISTORY_NAMES[1]);
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(HISTORY_NAMES[0]);
        auto* surface = cl.graph->image("G_Surface");
        auto* camera = cl.graph->buffer("Camera");
        if (!sample || !guide_img || !prev_guide || !prev_history || !motion || !out || !surface || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t out_slot;
            uint32_t history;
            uint32_t surface_index;
        } pc{ camera->device_address, sample->bindless_sampled, guide_img->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, history_valid ? 1u : 0u, surface->bindless_sampled };
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Specular GI temporal", gi_groups(out->extent.width), gi_groups(out->extent.height));
        history_written = true;
    };

    filter_pass.name = "SpecularGIFilter";
    filter_pass.category = PASS_CATEGORY_GI;
    filter_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(OUTPUT_NAME, gi_image(OUTPUT_NAME));
        gi_read(b, HISTORY_NAMES[0]);
        gi_read(b, DiffuseGIFeature::GUIDE_NAMES[0]);
        gi_read(b, "G_Surface");
        gi_write(b, OUTPUT_NAME);
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image(HISTORY_NAMES[0]);
        auto* guide_img = cl.graph->image(DiffuseGIFeature::GUIDE_NAMES[0]);
        auto* out = cl.graph->image(OUTPUT_NAME);
        auto* surface = cl.graph->image("G_Surface");
        if (!in || !guide_img || !out || !surface) return;
        struct Push {
            uint32_t history_index;
            uint32_t guide_index;
            uint32_t out_slot;
            uint32_t surface_index;
        } pc{ in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage, surface->bindless_sampled };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Specular GI filter", gi_groups(std::min(out->extent.width, in->extent.width)), gi_groups(std::min(out->extent.height, in->extent.height)));
    };
}

bool SpecularGIFeature::_fit(RenderGraph& g)
{
    bool fresh = false;
    for (uint32_t i = 0; i < 2; i++) fresh |= persistent.fit(ctx, g.epoch, history[i], "gi_specular_history", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT);
    if (fresh) history_written = false;
    return history[0].image && history[1].image;
}

Error SpecularGIFeature::create_resources()
{
    _create_passes();
    return Error::OK;
}

Error SpecularGIFeature::create_pipelines()
{
    const VkSpecializationMapEntry entry{ 0, 0, sizeof(VkBool32) };
    const VkBool32 specular = VK_TRUE;
    const VkSpecializationInfo spec{ 1, &entry, sizeof(specular), &specular };
    trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_SPECULAR_TRACE_COMP", "lighting/gi_specular_trace.comp");
    reconstruct_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_RECONSTRUCT_COMP", "lighting/gi_reconstruct.comp (specular)", &spec);
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_TEMPORAL_COMP", "lighting/gi_temporal.comp (specular)", &spec);
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_FILTER_COMP", "lighting/gi_filter.comp (specular)", &spec);
    return Error::OK;
}

void SpecularGIFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &trace_pipe, &reconstruct_pipe, &temporal_pipe, &filter_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    persistent.collect(ctx, 0, true);
    for (uint32_t i = 0; i < 2; i++) GiPersistent::release(ctx, history[i]);
    history_written = history_valid = active = false;
}

void SpecularGIFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !diffuse || !diffuse->active || !f->reflections || !g.image_resource("G_SpecMask")) {
        history_written = history_valid = false;
        return;
    }
    persistent.collect(ctx, g.epoch, false);
    if (!_fit(g) || !trace_pipe.pipeline || !reconstruct_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline) {
        history_written = history_valid = false;
        return;
    }

    history_valid = history_written && diffuse->guide_valid && f->hiz_history_valid;
    history_written = false;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        g.import_image(HISTORY_NAMES[i], &history[parity ^ i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }

    if (f->ray_tracing) {
        g.add(&trace_pass);
    } else {
        g.add(&trace_pass);
    }
    g.add(&reconstruct_pass);
    g.add(&temporal_pass);
    g.add(&filter_pass);
}

}
