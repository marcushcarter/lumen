#include <core/rendering/features/post/motion_blur_feature.h>
#include <core/rendering/features/post/upscale_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

static void _read(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

void MotionBlurFeature::_create_tile_pass()
{
    tile_pass.name = "Motion Blur Tiles";
    tile_pass.category = PASS_CATEGORY_POST;
    tile_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_image(TILES, _storage_image_info(TILES, tiles_x, tiles_y, VK_FORMAT_R16G16_SFLOAT));
        _read(b, "G_Motion");
        _write(b, TILES);
    };
    tile_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(TILES);
        if (!motion || !out) return;

        struct Push {
            uint32_t motion_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t render_width;
            uint32_t render_height;
            uint32_t output_width;
            uint32_t output_height;
            uint32_t tile;
            float scale;
            float max_radius;
        } pc{};
        pc.motion_index = motion->bindless_sampled;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.out_slot = out->bindless_storage;
        pc.render_width = motion->extent.width;
        pc.render_height = motion->extent.height;
        pc.output_width = width;
        pc.output_height = height;
        pc.tile = tile;
        pc.scale = ctx->frame->motion_blur * 0.5f;
        pc.max_radius = (float)tile;

        cl.dd->command_bind_pipeline(cl.cmd, tile_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Motion Blur Tiles", tiles_x, tiles_y);
    };
}

void MotionBlurFeature::_create_neighbor_pass()
{
    neighbor_pass.name = "Motion Blur Neighbors";
    neighbor_pass.category = PASS_CATEGORY_POST;
    neighbor_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_image(NEIGHBORS, _storage_image_info(NEIGHBORS, tiles_x, tiles_y, VK_FORMAT_R16G16_SFLOAT));
        _read(b, TILES);
        _write(b, NEIGHBORS);
    };
    neighbor_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* tiles = cl.graph->image(TILES);
        auto* out = cl.graph->image(NEIGHBORS);
        if (!tiles || !out) return;

        struct Push {
            uint32_t tiles_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t tiles_x;
            uint32_t tiles_y;
        } pc{};
        pc.tiles_index = tiles->bindless_sampled;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.out_slot = out->bindless_storage;
        pc.tiles_x = tiles_x;
        pc.tiles_y = tiles_y;

        cl.dd->command_bind_pipeline(cl.cmd, neighbor_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Motion Blur Neighbors", (tiles_x + 7) / 8, (tiles_y + 7) / 8);
    };
}

void MotionBlurFeature::_create_gather_pass()
{
    gather_pass.name = "Motion Blur";
    gather_pass.category = PASS_CATEGORY_POST;
    gather_pass.setup = [this](RenderGraph::Builder& b) {
        b.create_image(OUTPUT, _storage_image_info(OUTPUT, width, height));
        for (const char* name : { source, "G_Depth", "G_Motion", NEIGHBORS }) _read(b, name);
        _write(b, OUTPUT);
    };
    gather_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* color = cl.graph->image(source);
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* neighbors = cl.graph->image(NEIGHBORS);
        auto* out = cl.graph->image(OUTPUT);
        if (!color || !depth || !motion || !neighbors || !out) return;

        struct Push {
            uint32_t color_index;
            uint32_t depth_index;
            uint32_t motion_index;
            uint32_t neighbor_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t render_width;
            uint32_t render_height;
            uint32_t output_width;
            uint32_t output_height;
            uint32_t tile;
            float scale;
            float max_radius;
            float near_z;
            float far_z;
            uint32_t frame;
        } pc{};
        pc.color_index = color->bindless_sampled;
        pc.depth_index = depth->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.neighbor_index = neighbors->bindless_sampled;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.out_slot = out->bindless_storage;
        pc.render_width = depth->extent.width;
        pc.render_height = depth->extent.height;
        pc.output_width = width;
        pc.output_height = height;
        pc.tile = tile;
        pc.scale = ctx->frame->motion_blur * 0.5f;
        pc.max_radius = (float)tile;
        pc.near_z = ctx->frame->camera.near_z;
        pc.far_z = ctx->frame->camera.far_z;
        pc.frame = frame;

        cl.dd->command_bind_pipeline(cl.cmd, gather_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Motion Blur", (width + 7) / 8, (height + 7) / 8);
    };
}

Error MotionBlurFeature::create_resources()
{
    using enum Error;
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.name = "motion_blur";
    linear_sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(linear_sampler.bindless_sampler == UINT32_MAX, FAILED);
    _create_tile_pass();
    _create_neighbor_pass();
    _create_gather_pass();
    return OK;
}

Error MotionBlurFeature::create_pipelines()
{
    tile_pipe = _compute_pipeline(L"SHADERS_POST_MOTION_BLUR_TILE_COMP", "post/motion_blur_tile.comp");
    neighbor_pipe = _compute_pipeline(L"SHADERS_POST_MOTION_BLUR_NEIGHBOR_COMP", "post/motion_blur_neighbor.comp");
    gather_pipe = _compute_pipeline(L"SHADERS_POST_MOTION_BLUR_COMP", "post/motion_blur.comp");
    return Error::OK;
}

void MotionBlurFeature::destroy_resources()
{
    ctx->dd->pipeline_free(tile_pipe);
    ctx->dd->pipeline_free(neighbor_pipe);
    ctx->dd->pipeline_free(gather_pipe);
    tile_pipe = {};
    neighbor_pipe = {};
    gather_pipe = {};
    ctx->dd->sampler_free(linear_sampler);
}

void MotionBlurFeature::build(RenderGraph& g)
{
    const FrameData* f = ctx->frame;
    if (!f || f->dev || !f->lit || f->motion_blur <= 0.0f || f->upscale_reset) return;
    if (!tile_pipe.pipeline || !neighbor_pipe.pipeline || !gather_pipe.pipeline) return;
    if (!g.image_resource(UpscaleFeature::OUTPUT) || !g.image_resource("G_Depth") || !g.image_resource("G_Motion")) return;
    if (!f->output_width || !f->output_height) return;

    source = UpscaleFeature::OUTPUT;
    width = f->output_width;
    height = f->output_height;
    tile = std::max(MIN_TILE, height / TILE_DIVISOR);
    tiles_x = (width + tile - 1) / tile;
    tiles_y = (height + tile - 1) / tile;
    frame++;
    g.add(&tile_pass);
    g.add(&neighbor_pass);
    g.add(&gather_pass);
}

}
