#include <core/rendering/features/post/upscale_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

static drivers::UpscalerSdks::Texture _texture(const drivers::DeviceDriverVulkan::Image* p_image)
{
    drivers::UpscalerSdks::Texture t;
    if (!p_image) return t;
    t.image = p_image->image;
    t.format = p_image->format;
    t.width = p_image->extent.width;
    t.height = p_image->extent.height;
    return t;
}

static void _read_inputs(RenderGraph::Builder& b)
{
    for (const char* name : { "SceneColor", "G_Depth", "G_Motion" }) {
        b.read_image(name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
}

void UpscaleFeature::_create_sdk_pass()
{
    sdk_pass.name = "Upscale";
    sdk_pass.category = PASS_CATEGORY_POST;
    sdk_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = OUTPUT;
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = ctx->frame->output_width;
        ci.fixed_height = ctx->frame->output_height;
        b.create_image(OUTPUT, ci);
        _read_inputs(b);
        b.write_image(OUTPUT, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    sdk_pass.execute = [this](RenderGraph::CommandList& cl) {
        const FrameData& frame = *ctx->frame;
        auto* color = cl.graph->image("SceneColor");
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* out = cl.graph->image(OUTPUT);
        if (!color || !depth || !motion || !out) return;

        drivers::UpscalerSdks::Dispatch d;
        d.cmd = cl.cmd;
        d.color = _texture(color);
        d.depth = _texture(depth);
        d.motion = _texture(motion);
        d.output = _texture(out);
        d.jitter_x = frame.jitter_px.x;
        d.jitter_y = frame.jitter_px.y;
        d.motion_scale_x = -(float)color->extent.width;
        d.motion_scale_y = -(float)color->extent.height;
        d.frame_dt_ms = frame_dt_ms;
        d.pre_exposure = frame.camera.pre_exposure;
        d.near_z = frame.camera.near_z;
        d.far_z = frame.camera.far_z;
        d.fov_y = frame.fov_y;
        d.reset = frame.upscale_reset;

        if (!cl.dd->cd->upscalers.dispatch(frame.upscaler, d)) {
            log_write("Upscale: dispatch failed, falling back to Lumen TAA.");
            failed = frame.upscaler;
        }
        cl.dd->command_bind_compute_uniform_sets(cl.cmd, { cl.dd->bindless_heap.set });
        cl.dd->command_bind_graphics_uniform_sets(cl.cmd, { cl.dd->bindless_heap.set });
    };
}

void UpscaleFeature::_create_taa_pass()
{
    taa_pass.name = "TAA";
    taa_pass.category = PASS_CATEGORY_POST;
    taa_pass.setup = [](RenderGraph::Builder& b) {
        _read_inputs(b);
        b.read_image(HISTORY, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.write_image(OUTPUT, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    taa_pass.execute = [this](RenderGraph::CommandList& cl) {
        const FrameData& frame = *ctx->frame;
        auto* color = cl.graph->image("SceneColor");
        auto* depth = cl.graph->image("G_Depth");
        auto* motion = cl.graph->image("G_Motion");
        auto* hist = cl.graph->image(HISTORY);
        auto* out = cl.graph->image(OUTPUT);
        if (!color || !depth || !motion || !hist || !out) return;

        struct Push {
            uint32_t color_index;
            uint32_t depth_index;
            uint32_t motion_index;
            uint32_t history_index;
            uint32_t out_slot;
            uint32_t sampler_index;
            uint32_t render_width;
            uint32_t render_height;
            uint32_t output_width;
            uint32_t output_height;
            float jitter_x;
            float jitter_y;
            float exposure_ratio;
            uint32_t history_valid;
        } pc{};
        pc.color_index = color->bindless_sampled;
        pc.depth_index = depth->bindless_sampled;
        pc.motion_index = motion->bindless_sampled;
        pc.history_index = hist->bindless_sampled;
        pc.out_slot = out->bindless_storage;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.render_width = color->extent.width;
        pc.render_height = color->extent.height;
        pc.output_width = out->extent.width;
        pc.output_height = out->extent.height;
        pc.jitter_x = frame.jitter_px.x;
        pc.jitter_y = frame.jitter_px.y;
        const float exposure = frame.camera.pre_exposure > 0.0f ? frame.camera.pre_exposure : 1.0f;
        pc.exposure_ratio = exposure / std::max(history_exposure, 1e-30f);
        pc.history_valid = history_valid && !frame.upscale_reset ? 1u : 0u;
        history_exposure = exposure;

        cl.dd->command_bind_pipeline(cl.cmd, taa_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("TAA", (pc.output_width + 7) / 8, (pc.output_height + 7) / 8);
    };
}

void UpscaleFeature::_history_fit(RenderGraph& g, uint32_t p_width, uint32_t p_height)
{
    if (history[0].image && history[0].extent.width == p_width && history[0].extent.height == p_height) return;
    for (drivers::DeviceDriverVulkan::Image& img : history) {
        if (img.image) retired.emplace_back(g.epoch, std::move(img));
        img = {};
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "taa_history";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
        ci.fixed_width = p_width;
        ci.fixed_height = p_height;
        ci.pool = ctx->dd->image_persistent_pool;
        img = ctx->dd->image_create_dedicated(ci, { p_width, p_height });
    }
    history_written = false;
}

void UpscaleFeature::_collect(uint64_t p_epoch, bool p_all)
{
    for (size_t i = 0; i < retired.size();) {
        if (p_all || p_epoch >= retired[i].first + ctx->graph->frame_count) {
            ctx->dd->image_free(retired[i].second);
            retired[i] = std::move(retired.back());
            retired.pop_back();
        } else {
            ++i;
        }
    }
}

Error UpscaleFeature::create_resources()
{
    using enum Error;
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.name = "taa";
    linear_sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(linear_sampler.bindless_sampler == UINT32_MAX, FAILED);
    failed = drivers::Upscaler::OFF;
    last_time = {};
    history_written = false;
    _create_sdk_pass();
    _create_taa_pass();
    return OK;
}

Error UpscaleFeature::create_pipelines()
{
    taa_pipe = _compute_pipeline(L"SHADERS_POST_TAA_COMP", "post/taa.comp");
    return Error::OK;
}

void UpscaleFeature::destroy_resources()
{
    ctx->dd->pipeline_free(taa_pipe);
    taa_pipe = {};
    _collect(0, true);
    for (drivers::DeviceDriverVulkan::Image& img : history) {
        if (img.image) ctx->dd->image_free(img);
        img = {};
    }
    ctx->dd->sampler_free(linear_sampler);
    history_written = false;
}

void UpscaleFeature::build(RenderGraph& g)
{
    const auto now = std::chrono::steady_clock::now();
    if (last_time.time_since_epoch().count() != 0) frame_dt_ms = std::clamp(std::chrono::duration<float, std::milli>(now - last_time).count(), 0.1f, 1000.0f);
    last_time = now;

    const FrameData* f = ctx->frame;
    const bool ready = f && f->upscaler != drivers::Upscaler::OFF && f->output_width && f->output_height
        && g.image_resource("SceneColor") && g.image_resource("G_Depth") && g.image_resource("G_Motion");
    if (!ready) {
        history_written = false;
        return;
    }

    if (f->upscaler != drivers::Upscaler::TAA && f->upscaler != failed) {
        history_written = false;
        g.add(&sdk_pass);
        return;
    }

    _collect(g.epoch, false);
    _history_fit(g, f->output_width, f->output_height);
    if (!history[0].image || !history[1].image || !taa_pipe.pipeline) {
        history_written = false;
        return;
    }
    parity ^= 1u;
    g.import_image(HISTORY, &history[parity ^ 1u], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.import_image(OUTPUT, &history[parity], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT, true);
    g.add(&taa_pass);
    history_valid = history_written;
    history_written = true;
}

}
