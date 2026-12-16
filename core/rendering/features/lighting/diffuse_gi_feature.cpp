#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

void DiffuseGIFeature::_create_passes()
{
    trace_pass.name = "DiffuseGITrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(SAMPLE_NAME, gi_tile_image(SAMPLE_NAME, b.graph->width, b.graph->height));
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", COLOR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, SAMPLE_NAME);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(COLOR_NAME);
        auto* out = cl.graph->image(SAMPLE_NAME);
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!depth || !normal || !motion || !color || !out || !camera || !light) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
        } pc{ camera->device_address, light->device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, cl.graph->width, cl.graph->height };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI trace", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    reconstruct_pass.name = "DiffuseGIReconstruct";
    reconstruct_pass.category = PASS_CATEGORY_GI;
    reconstruct_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(CURRENT_NAME, gi_image(CURRENT_NAME));
        for (const char* name : { "G_Depth", "G_Normal", "G_Surface", SAMPLE_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, GUIDE_NAMES[0]);
        gi_write(b, CURRENT_NAME);
    };
    reconstruct_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* sample = cl.graph->image(SAMPLE_NAME);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* out = cl.graph->image(CURRENT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !surface || !sample || !guide_img || !out || !camera) return;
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
        } pc{ camera->device_address, sample->bindless_sampled, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, guide_img->bindless_storage, out->bindless_storage, frame, cl.graph->width, cl.graph->height };
        cl.dd->command_bind_pipeline(cl.cmd, reconstruct_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI reconstruct", gi_groups(std::min(out->extent.width, guide_img->extent.width)), gi_groups(std::min(out->extent.height, guide_img->extent.height)));
        guide_written = true;
    };

    temporal_pass.name = "DiffuseGITemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { CURRENT_NAME, GUIDE_NAMES[0], GUIDE_NAMES[1], HISTORY_NAMES[1], "G_Motion" }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, HISTORY_NAMES[0]);
    };
    temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* current = cl.graph->image(CURRENT_NAME);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* prev_guide = cl.graph->image(GUIDE_NAMES[1]);
        auto* prev_history = cl.graph->image(HISTORY_NAMES[1]);
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(HISTORY_NAMES[0]);
        auto* camera = cl.graph->buffer("Camera");
        if (!current || !guide_img || !prev_guide || !prev_history || !motion || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t sample_index;
            uint32_t guide_index;
            uint32_t prev_guide_index;
            uint32_t prev_history_index;
            uint32_t motion_index;
            uint32_t out_slot;
            uint32_t history;
        } pc{ camera->device_address, current->bindless_sampled, guide_img->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, history_valid ? 1u : 0u };
        cl.dd->command_bind_pipeline(cl.cmd, temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI temporal", gi_groups(out->extent.width), gi_groups(out->extent.height));
        history_written = true;
    };

    filter_pass.name = "DiffuseGIFilter";
    filter_pass.category = PASS_CATEGORY_GI;
    filter_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(OUTPUT_NAME, gi_image(OUTPUT_NAME));
        gi_read(b, HISTORY_NAMES[0]);
        gi_read(b, GUIDE_NAMES[0]);
        gi_write(b, OUTPUT_NAME);
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image(HISTORY_NAMES[0]);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* out = cl.graph->image(OUTPUT_NAME);
        if (!in || !guide_img || !out) return;
        struct Push {
            uint32_t history_index;
            uint32_t guide_index;
            uint32_t out_slot;
        } pc{ in->bindless_sampled, guide_img->bindless_sampled, out->bindless_storage };
        cl.dd->command_bind_pipeline(cl.cmd, filter_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI filter", gi_groups(std::min(out->extent.width, in->extent.width)), gi_groups(std::min(out->extent.height, in->extent.height)));
    };

    capture_pass.name = "GICapture";
    capture_pass.category = PASS_CATEGORY_GI;
    capture_pass.never_cull = true;
    capture_pass.setup = [](RenderGraph::Builder& b) {
        gi_read(b, "SceneColor");
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, COLOR_NAME);
    };
    capture_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* color = cl.graph->image("SceneColor");
        auto* out = cl.graph->image(COLOR_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t color_index;
            uint32_t out_slot;
            int32_t size[2];
        } pc{ camera->device_address, color->bindless_sampled, out->bindless_storage, { (int32_t)std::min(color->extent.width, out->extent.width), (int32_t)std::min(color->extent.height, out->extent.height) } };
        cl.dd->command_bind_pipeline(cl.cmd, capture_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("GI capture", gi_groups((uint32_t)pc.size[0]), gi_groups((uint32_t)pc.size[1]));
        captured = true;
    };
}

bool DiffuseGIFeature::_fit(RenderGraph& g)
{
    bool fresh = false;
    for (uint32_t i = 0; i < 2; i++) {
        fresh |= persistent.fit(ctx, g.epoch, guide[i], "gi_guide", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT);
        fresh |= persistent.fit(ctx, g.epoch, history[i], "gi_diffuse_history", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT);
    }
    if (fresh) guide_written = history_written = false;
    if (persistent.fit(ctx, g.epoch, prev_color, "gi_prev_color", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT)) captured = false;
    return guide[0].image && guide[1].image && history[0].image && history[1].image && prev_color.image;
}

void DiffuseGIFeature::_reset()
{
    guide_written = guide_valid = history_written = history_valid = captured = color_ready = active = false;
}

void DiffuseGIFeature::add_capture(RenderGraph& g)
{
    if (!active || !g.image_resource("SceneColor")) return;
    g.add(&capture_pass);
}

Error DiffuseGIFeature::create_resources()
{
    _create_passes();
    return Error::OK;
}

Error DiffuseGIFeature::create_pipelines()
{
    const VkSpecializationMapEntry entry{ 0, 0, sizeof(VkBool32) };
    const VkBool32 diffuse = VK_FALSE;
    const VkSpecializationInfo spec{ 1, &entry, sizeof(diffuse), &diffuse };
    trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_TRACE_COMP", "lighting/gi_diffuse_trace.comp");
    reconstruct_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_RECONSTRUCT_COMP", "lighting/gi_reconstruct.comp (diffuse)", &spec);
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_TEMPORAL_COMP", "lighting/gi_temporal.comp (diffuse)", &spec);
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_FILTER_COMP", "lighting/gi_filter.comp (diffuse)", &spec);
    capture_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_CAPTURE_COMP", "lighting/gi_capture.comp");
    return Error::OK;
}

void DiffuseGIFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &trace_pipe, &reconstruct_pipe, &temporal_pipe, &filter_pipe, &capture_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    persistent.collect(ctx, 0, true);
    for (uint32_t i = 0; i < 2; i++) {
        GiPersistent::release(ctx, guide[i]);
        GiPersistent::release(ctx, history[i]);
    }
    GiPersistent::release(ctx, prev_color);
    _reset();
}

void DiffuseGIFeature::build(RenderGraph& g)
{
    active = false;
    FrameData* f = ctx->frame;
    if (!f || !f->lit || f->dev || g.width == 0 || g.height == 0 || !g.image_resource("G_Depth") || !g.image_resource("G_Normal") || !g.image_resource("G_Motion") || !g.image_resource("G_Surface")) {
        _reset();
        return;
    }
    persistent.collect(ctx, g.epoch, false);
    if (!_fit(g) || !trace_pipe.pipeline || !reconstruct_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline || !capture_pipe.pipeline) {
        _reset();
        return;
    }

    guide_valid = guide_written;
    history_valid = history_written && guide_written && f->hiz_history_valid;
    guide_written = history_written = false;
    color_ready = captured;
    captured = false;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(HISTORY_NAMES[i], &history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image(COLOR_NAME, &prev_color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);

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
