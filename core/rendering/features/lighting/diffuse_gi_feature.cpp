#include <core/rendering/features/lighting/diffuse_gi_feature.h>
#include <core/rendering/frame_data.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/features/lighting/sdf_feature.h>
#include <core/rendering/features/lighting/radiance_cache_feature.h>
#include <algorithm>

namespace lumen {

void DiffuseGIFeature::_create_passes()
{
    near_pass.name = "DiffuseGINear";
    near_pass.category = PASS_CATEGORY_GI;
    near_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(NEAR_NAME, gi_block_image(NEAR_NAME, b.graph->width, b.graph->height, GI_NEAR_BLOCK));
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", COLOR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, NEAR_NAME);
    };
    near_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(COLOR_NAME);
        auto* out = cl.graph->image(NEAR_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !motion || !color || !out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            float color_scale;
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, cl.graph->width, cl.graph->height, color_scale };
        cl.dd->command_bind_pipeline(cl.cmd, near_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI near", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    trace_pass.name = "DiffuseGITrace";
    trace_pass.category = PASS_CATEGORY_GI;
    trace_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(SAMPLE_NAME, gi_tile_image(SAMPLE_NAME, b.graph->width, b.graph->height));
        b.create_image(HIT_NAME, gi_tile_image(HIT_NAME, b.graph->width, b.graph->height, VK_FORMAT_R32G32B32A32_UINT));
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", COLOR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        b.read_buffer("DirectLight", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        SunShadowFeature::read(b);
        SdfFeature::read(b);
        if (b.graph->buffer_resource(SdfFeature::MATERIALS_NAME)) b.read_buffer(SdfFeature::MATERIALS_NAME, GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        if (b.graph->buffer_resource("TerrainHeights")) {
            b.read_buffer("Terrain", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
            b.read_buffer("TerrainHeights", GI_COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        }
        RadianceCacheFeature::write(b);
        gi_write(b, SAMPLE_NAME);
        gi_write(b, HIT_NAME);
    };
    trace_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* color = cl.graph->image(COLOR_NAME);
        auto* out = cl.graph->image(SAMPLE_NAME);
        auto* hit = cl.graph->image(HIT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        if (!depth || !normal || !motion || !color || !out || !hit || !camera || !light) return;
        auto* materials = cl.graph->buffer(SdfFeature::MATERIALS_NAME);
        auto* terrain = cl.graph->buffer("TerrainHeights") ? cl.graph->buffer("Terrain") : nullptr;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress shadows;
            VkDeviceAddress clipmap;
            VkDeviceAddress materials;
            VkDeviceAddress terrain;
            VkDeviceAddress cache;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t color_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            float color_scale;
            uint32_t hit_slot;
        } pc{ camera->device_address, light->device_address, SunShadowFeature::address(cl), SdfFeature::address(cl), materials ? materials->device_address : 0, terrain ? terrain->device_address : 0, RadianceCacheFeature::address(cl), depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, color_ready ? color->bindless_sampled : UINT32_MAX, cl.dd->default_sampler.bindless_sampler, out->bindless_storage, frame, cl.graph->width, cl.graph->height, color_scale, hit->bindless_storage };
        static_assert(sizeof(Push) <= drivers::DeviceDriverVulkan::BindlessHeap::PUSH_CONSTANT_SIZE);
        cl.dd->command_bind_pipeline(cl.cmd, trace_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI trace", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    restir_temporal_pass.name = "DiffuseGIRestirTemporal";
    restir_temporal_pass.category = PASS_CATEGORY_GI;
    restir_temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { "G_Depth", "G_Normal", "G_Motion", SAMPLE_NAME, HIT_NAME }) gi_read(b, name);
        for (const char* name : RESERVOIR_NAMES[1]) gi_read(b, name);
        for (const char* name : RESERVOIR_NAMES[0]) gi_write(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
    };
    restir_temporal_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* motion = cl.graph->image("G_Motion");
        auto* sample = cl.graph->image(SAMPLE_NAME);
        auto* hit = cl.graph->image(HIT_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!depth || !normal || !motion || !sample || !hit || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t depth_index;
            uint32_t normal_index;
            uint32_t motion_index;
            uint32_t sample_index;
            uint32_t hit_index;
            uint32_t prev_index[3];
            uint32_t out_slot[3];
            uint32_t frame;
            uint32_t width;
            uint32_t height;
            uint32_t history;
        } pc{ camera->device_address, depth->bindless_sampled, normal->bindless_sampled, motion->bindless_sampled, sample->bindless_sampled, hit->bindless_sampled, {}, {}, frame, cl.graph->width, cl.graph->height, reservoir_valid ? 1u : 0u };
        for (uint32_t k = 0; k < 3; k++) {
            auto* prev = cl.graph->image(RESERVOIR_NAMES[1][k]);
            auto* cur = cl.graph->image(RESERVOIR_NAMES[0][k]);
            if (!prev || !cur) return;
            pc.prev_index[k] = prev->bindless_sampled;
            pc.out_slot[k] = cur->bindless_storage;
        }
        cl.dd->command_bind_pipeline(cl.cmd, restir_temporal_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI ReSTIR temporal", gi_groups(sample->extent.width), gi_groups(sample->extent.height));
        reservoir_written = true;
    };

    restir_spatial_pass.name = "DiffuseGIRestirSpatial";
    restir_spatial_pass.category = PASS_CATEGORY_GI;
    restir_spatial_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(RESTIR_NAME, gi_tile_image(RESTIR_NAME, b.graph->width, b.graph->height));
        for (const char* name : RESERVOIR_NAMES[0]) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, RESTIR_NAME);
    };
    restir_spatial_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* out = cl.graph->image(RESTIR_NAME);
        auto* camera = cl.graph->buffer("Camera");
        if (!out || !camera) return;
        struct Push {
            VkDeviceAddress camera;
            uint32_t reservoir_index[3];
            uint32_t out_slot;
            uint32_t frame;
            uint32_t width;
            uint32_t height;
        } pc{ camera->device_address, {}, out->bindless_storage, frame, cl.graph->width, cl.graph->height };
        for (uint32_t k = 0; k < 3; k++) {
            auto* cur = cl.graph->image(RESERVOIR_NAMES[0][k]);
            if (!cur) return;
            pc.reservoir_index[k] = cur->bindless_sampled;
        }
        cl.dd->command_bind_pipeline(cl.cmd, restir_spatial_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI ReSTIR spatial", gi_groups(out->extent.width), gi_groups(out->extent.height));
    };

    reconstruct_pass.name = "DiffuseGIReconstruct";
    reconstruct_pass.category = PASS_CATEGORY_GI;
    reconstruct_pass.setup = [](RenderGraph::Builder& b) {
        b.create_image(CURRENT_NAME, gi_image(CURRENT_NAME));
        for (const char* name : { "G_Depth", "G_Normal", "G_Surface", RESTIR_NAME, NEAR_NAME }) gi_read(b, name);
        b.read_buffer("Camera", GI_COMPUTE, VK_ACCESS_2_UNIFORM_READ_BIT);
        gi_write(b, GUIDE_NAMES[0]);
        gi_write(b, CURRENT_NAME);
    };
    reconstruct_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* depth = cl.graph->image("G_Depth");
        auto* normal = cl.graph->image("G_Normal");
        auto* surface = cl.graph->image("G_Surface");
        auto* sample = cl.graph->image(RESTIR_NAME);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
        auto* near_img = cl.graph->image(NEAR_NAME);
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
            uint32_t mask_index;
            uint32_t near_index;
        } pc{ camera->device_address, sample->bindless_sampled, depth->bindless_sampled, normal->bindless_sampled, surface->bindless_sampled, guide_img->bindless_storage, out->bindless_storage, frame, cl.graph->width, cl.graph->height, UINT32_MAX, near_img ? near_img->bindless_sampled : UINT32_MAX };
        cl.dd->command_bind_pipeline(cl.cmd, reconstruct_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Diffuse GI reconstruct", gi_groups(std::min(out->extent.width, guide_img->extent.width)), gi_groups(std::min(out->extent.height, guide_img->extent.height)));
        guide_written = true;
    };

    temporal_pass.name = "DiffuseGITemporal";
    temporal_pass.category = PASS_CATEGORY_GI;
    temporal_pass.setup = [](RenderGraph::Builder& b) {
        for (const char* name : { CURRENT_NAME, GUIDE_NAMES[0], GUIDE_NAMES[1], HISTORY_NAMES[1], "G_Motion", "G_Surface" }) gi_read(b, name);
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
        auto* surface = cl.graph->image("G_Surface");
        auto* camera = cl.graph->buffer("Camera");
        if (!current || !guide_img || !prev_guide || !prev_history || !motion || !out || !surface || !camera) return;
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
        } pc{ camera->device_address, current->bindless_sampled, guide_img->bindless_sampled, prev_guide->bindless_sampled, prev_history->bindless_sampled, motion->bindless_sampled, out->bindless_storage, history_valid ? 1u : 0u, surface->bindless_sampled };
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
        gi_read(b, "G_Surface");
        gi_write(b, OUTPUT_NAME);
    };
    filter_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image(HISTORY_NAMES[0]);
        auto* guide_img = cl.graph->image(GUIDE_NAMES[0]);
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
        cl.dispatch("Diffuse GI filter", gi_groups(std::min(out->extent.width, in->extent.width)), gi_groups(std::min(out->extent.height, in->extent.height)));
    };
}

bool DiffuseGIFeature::_fit(RenderGraph& g)
{
    bool fresh = false;
    for (uint32_t i = 0; i < 2; i++) {
        fresh |= persistent.fit(ctx, g.epoch, guide[i], "gi_guide", g.width, g.height, VK_FORMAT_R32_UINT);
        fresh |= persistent.fit(ctx, g.epoch, history[i], "gi_diffuse_history", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT);
    }
    if (fresh) guide_written = history_written = false;
    bool reservoir_fresh = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) reservoir_fresh |= persistent.fit(ctx, g.epoch, reservoir[i][k], "gi_reservoir", gi_tiles(g.width), gi_tiles(g.height), VK_FORMAT_R32G32B32A32_UINT);
    }
    if (reservoir_fresh) reservoir_written = false;
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) {
            if (!reservoir[i][k].image) return false;
        }
    }
    bool color_fresh = false;
    for (uint32_t i = 0; i < 2; i++) color_fresh |= persistent.fit(ctx, g.epoch, color[i], "scene_color", g.width, g.height, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    if (color_fresh) color_written = false;
    return guide[0].image && guide[1].image && history[0].image && history[1].image && color[0].image && color[1].image;
}

void DiffuseGIFeature::_reset()
{
    guide_written = guide_valid = history_written = history_valid = color_written = color_ready = reservoir_written = reservoir_valid = active = false;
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
    near_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_NEAR_COMP", "lighting/gi_diffuse_near.comp");
    trace_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_DIFFUSE_TRACE_COMP", "lighting/gi_diffuse_trace.comp");
    restir_temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_RESTIR_TEMPORAL_COMP", "lighting/gi_restir_temporal.comp");
    restir_spatial_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_RESTIR_SPATIAL_COMP", "lighting/gi_restir_spatial.comp");
    reconstruct_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_RECONSTRUCT_COMP", "lighting/gi_reconstruct.comp (diffuse)", &spec);
    temporal_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_TEMPORAL_COMP", "lighting/gi_temporal.comp (diffuse)", &spec);
    filter_pipe = _compute_pipeline(L"SHADERS_LIGHTING_GI_FILTER_COMP", "lighting/gi_filter.comp (diffuse)", &spec);
    return Error::OK;
}

void DiffuseGIFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &near_pipe, &trace_pipe, &restir_temporal_pipe, &restir_spatial_pipe, &reconstruct_pipe, &temporal_pipe, &filter_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    persistent.collect(ctx, 0, true);
    for (uint32_t i = 0; i < 2; i++) {
        GiPersistent::release(ctx, guide[i]);
        GiPersistent::release(ctx, history[i]);
    }
    for (uint32_t i = 0; i < 2; i++) GiPersistent::release(ctx, color[i]);
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) GiPersistent::release(ctx, reservoir[i][k]);
    }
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
    if (!_fit(g) || !near_pipe.pipeline || !trace_pipe.pipeline || !restir_temporal_pipe.pipeline || !restir_spatial_pipe.pipeline || !reconstruct_pipe.pipeline || !temporal_pipe.pipeline || !filter_pipe.pipeline) {
        _reset();
        return;
    }

    guide_valid = guide_written;
    history_valid = history_written && guide_written && f->hiz_history_valid;
    reservoir_valid = reservoir_written && f->hiz_history_valid;
    guide_written = history_written = reservoir_written = false;
    color_ready = color_written;
    color_written = true;
    color_scale = 1.0f / std::max(exposure, 1e-8f);
    exposure = f->camera.pre_exposure;
    active = true;
    parity ^= 1u;
    frame++;

    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t slot = parity ^ i;
        g.import_image(GUIDE_NAMES[i], &guide[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
        g.import_image(HISTORY_NAMES[i], &history[slot], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    for (uint32_t i = 0; i < 2; i++) {
        for (uint32_t k = 0; k < 3; k++) g.import_image(RESERVOIR_NAMES[i][k], &reservoir[parity ^ i][k], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    }
    g.import_image(SCENE_NAME, &color[parity], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.import_image(COLOR_NAME, &color[parity ^ 1u], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, GI_COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);

    g.add(&near_pass);
    if (f->ray_tracing) {
        g.add(&trace_pass);
    } else {
        g.add(&trace_pass);
    }
    g.add(&restir_temporal_pass);
    g.add(&restir_spatial_pass);
    g.add(&reconstruct_pass);
    g.add(&temporal_pass);
    g.add(&filter_pass);
}

}
