#include <core/rendering/features/post/post_process_feature.h>
#include <core/rendering/features/post/upscale_feature.h>
#include <core/rendering/features/post/motion_blur_feature.h>
#include <core/rendering/frame_data.h>
#include <core/io/embedded_resource.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace lumen {

void PostProcessFeature::_create_histogram_pass()
{
    histogram_pass.name = "Exposure Histogram";
    histogram_pass.category = PASS_CATEGORY_POST;
    histogram_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("DirectLight", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_image("SceneColor", VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        b.write_buffer("ExposureHistogram", VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    histogram_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* camera = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* src = cl.graph->image("SceneColor");
        auto* out = cl.graph->buffer("ExposureHistogram");
        if (!camera || !light || !src || !out || src->extent.width == 0 || src->extent.height == 0) return;

        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress histogram;
            uint32_t src_index;
            uint32_t width;
            uint32_t height;
            float min_log;
            float max_log;
        } pc{};
        pc.camera = camera->device_address;
        pc.light = light->device_address;
        pc.histogram = out->device_address;
        pc.src_index = src->bindless_sampled;
        pc.width = src->extent.width;
        pc.height = src->extent.height;
        pc.min_log = HISTOGRAM_MIN_LOG;
        pc.max_log = HISTOGRAM_MAX_LOG;

        cl.dd->command_bind_pipeline(cl.cmd, histogram_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Exposure Histogram", 1);
    };
}

void PostProcessFeature::_create_composite_pass()
{
    composite_pass.name = "Composite";
    composite_pass.category = PASS_CATEGORY_POST;
    composite_pass.setup = [this](RenderGraph::Builder& b) {
        drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
        ci.name = "DisplayColor";
        ci.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        if (ctx->frame->output_width && ctx->frame->output_height && !ctx->frame->dev) {
            ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
            ci.fixed_width = ctx->frame->output_width;
            ci.fixed_height = ctx->frame->output_height;
        }
        b.create_image("DisplayColor", ci);
        b.read_image(source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        if (blur) {
            b.read_image(MotionBlurFeature::NEIGHBORS, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            b.read_image(MotionBlurFeature::PACKED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        }
        b.write_image("DisplayColor", VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    };
    composite_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* src = cl.graph->image(source);
        auto* out = cl.graph->image("DisplayColor");
        if (!src || !out) return;

        struct Push {
            uint32_t src_index;
            uint32_t sampler_index;
            uint32_t out_slot;
            uint32_t width;
            uint32_t height;
            float contrast;
            float night;
            float hdr_peak;
            uint32_t blur_tiles_index;
            uint32_t blur_packed_index;
            uint32_t render_width;
            uint32_t render_height;
            uint32_t blur_tile;
            uint32_t frame;
        } pc{};
        pc.src_index = src->bindless_sampled;
        pc.sampler_index = linear_sampler.bindless_sampler;
        pc.out_slot = out->bindless_storage;
        pc.width = out->extent.width;
        pc.height = out->extent.height;
        pc.contrast = ctx->frame->contrast;
        pc.night = ctx->frame->dev ? 0.0f : ctx->frame->night;
        pc.hdr_peak = ctx->frame->hdr_peak;
        auto* tiles = blur ? cl.graph->image(MotionBlurFeature::NEIGHBORS) : nullptr;
        auto* packed = blur ? cl.graph->image(MotionBlurFeature::PACKED) : nullptr;
        if (tiles && packed && motion_blur->tile) {
            pc.blur_tiles_index = tiles->bindless_sampled;
            pc.blur_packed_index = packed->bindless_sampled;
            pc.render_width = packed->extent.width;
            pc.render_height = packed->extent.height;
            pc.blur_tile = motion_blur->tile;
            pc.frame = motion_blur->frame;
        }

        cl.dd->command_bind_pipeline(cl.cmd, composite_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Composite", (pc.width + 7) / 8, (pc.height + 7) / 8);
    };
}

bool PostProcessFeature::_histogram_ev(const uint32_t* p_bins, float& r_ev) const
{
    uint64_t total = 0;
    for (uint32_t i = 0; i < HISTOGRAM_BINS; i++) total += p_bins[i];
    if (total == 0) return false;
    const double low = (double)total * HISTOGRAM_LOW;
    const double high = (double)total * HISTOGRAM_HIGH;
    const float bin_size = (HISTOGRAM_MAX_LOG - HISTOGRAM_MIN_LOG) / (float)HISTOGRAM_BINS;
    double below = 0.0;
    double weight = 0.0;
    double sum = 0.0;
    for (uint32_t i = 0; i < HISTOGRAM_BINS; i++) {
        const double count = (double)p_bins[i];
        const double kept = std::max(0.0, std::min(below + count, high) - std::max(below, low));
        below += count;
        if (kept <= 0.0) continue;
        sum += kept * (double)(HISTOGRAM_MIN_LOG + ((float)i + 0.5f) * bin_size);
        weight += kept;
    }
    if (weight <= 0.0) return false;
    r_ev = (float)(sum / weight);
    return true;
}

void PostProcessFeature::_exposure_update()
{
    FrameData& frame = *ctx->frame;
    const uint32_t slot = ctx->graph->current_frame;
    const auto now = std::chrono::steady_clock::now();
    const float dt = last_time.time_since_epoch().count() == 0 ? 0.0f : std::min(std::chrono::duration<float>(now - last_time).count(), 1.0f);
    last_time = now;
    if (slot >= histogram_readback.size() || !histogram_written[slot]) return;

    histogram_written[slot] = 0;
    ctx->dd->buffer_invalidate(histogram_readback[slot]);
    const uint32_t* data = static_cast<const uint32_t*>(histogram_readback[slot].mapped);
    float measured;
    if (!_histogram_ev(data, measured)) return;
    float reference;
    std::memcpy(&reference, data + HISTOGRAM_BINS, sizeof(float));
    const float scale_ev = std::log2(std::max(histogram_scale[slot], 1e-30f));
    measured -= scale_ev;

    const EnvironmentSettings& env = frame.environment;
    float target = measured;
    if (std::isfinite(reference) && reference > 0.0f) {
        const float reference_ev = std::log2(reference) - scale_ev;
        if (!reference_valid) reference_log = reference_ev;
        else reference_log += (reference_ev - reference_log) * (1.0f - std::exp(-dt * REFERENCE_SPEED));
        reference_valid = true;
        frame.light_reference = std::exp2(reference_log);
        const float range = std::max(env.exposure_adapt_range, 0.0f);
        target = std::clamp(measured, reference_ev - range, reference_ev + range);
    }
    target = std::clamp(target, EXPOSURE_MIN_EV, EXPOSURE_MAX_EV);
    if (!adapted_valid || !frame.hiz_history_valid) adapted_ev = target;
    else adapted_ev += (target - adapted_ev) * (1.0f - std::exp(-dt * std::max(env.exposure_speed, 0.0f)));
    adapted_valid = true;
    const float t = std::clamp((NIGHT_EV_START - adapted_ev) / (NIGHT_EV_START - NIGHT_EV_END), 0.0f, 1.0f);
    frame.night = t * t * (3.0f - 2.0f * t);
    frame.exposure = EXPOSURE_KEY * std::exp2(env.exposure_compensation + env.night_exposure * frame.night - adapted_ev);
}

Error PostProcessFeature::create_resources()
{
    using enum Error;
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.name = "composite";
    linear_sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(linear_sampler.bindless_sampler == UINT32_MAX, FAILED);

    const uint32_t count = ctx->graph->frame_count;
    histogram_readback.resize(count);
    histogram_written.assign(count, 0);
    histogram_scale.assign(count, 1.0f);
    reference_valid = false;
    for (uint32_t i = 0; i < count; i++) {
        drivers::DeviceDriverVulkan::BufferCreateInfo ci{};
        ci.size = (HISTOGRAM_BINS + 1) * sizeof(uint32_t);
        ci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ci.device_local = false;
        ci.host_visible = true;
        ci.cpu_read = true;
        ci.name = "ExposureHistogram";
        histogram_readback[i] = ctx->dd->buffer_create(ci);
        LUMEN_ERR_FAIL_COND_V(!histogram_readback[i].buffer, FAILED);
    }
    adapted_valid = false;
    _create_histogram_pass();
    _create_composite_pass();
    return OK;
}

Error PostProcessFeature::create_pipelines()
{
    EmbeddedResource::Blob blob = EmbeddedResource::load(L"SHADERS_POST_COMPOSITE_COMP");
    VkShaderModule cs = ctx->dd->shader_create({ .stage = drivers::DeviceDriverVulkan::ShaderStage::COMPUTE, .glsl = (const char*)blob.data, .glsl_size = blob.size, .name = "post/composite.comp" });
    composite_pipe = ctx->dd->compute_pipeline_create({ .compute_shader = cs, .name = "post/composite" });
    ctx->dd->shader_free(cs);
    histogram_pipe = _compute_pipeline(L"SHADERS_POST_EXPOSURE_HISTOGRAM_COMP", "post/exposure_histogram.comp");
    return Error::OK;
}

void PostProcessFeature::destroy_resources()
{
    ctx->dd->pipeline_free(composite_pipe);
    ctx->dd->pipeline_free(histogram_pipe);
    for (drivers::DeviceDriverVulkan::Buffer& b : histogram_readback) ctx->dd->buffer_free(b);
    histogram_readback.clear();
    histogram_written.clear();
    ctx->dd->sampler_free(linear_sampler);
}

void PostProcessFeature::build(RenderGraph& g)
{
    if (!g.image_resource("SceneColor") || g.image_resource("DisplayColor")) return;
    const FrameData* f = ctx->frame;
    if (f && !f->dev && f->lit && histogram_pipe.pipeline) {
        _exposure_update();
        const uint32_t slot = g.current_frame;
        if (slot < histogram_readback.size()) {
            g.import_buffer("ExposureHistogram", &histogram_readback[slot], VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT, true);
            g.add(&histogram_pass);
            histogram_written[slot] = 1;
            histogram_scale[slot] = ctx->frame->direct_light.light_scale;
        }
    }
    source = g.image_resource(UpscaleFeature::OUTPUT) ? UpscaleFeature::OUTPUT : "SceneColor";
    blur = motion_blur && motion_blur->tile && g.image_resource(MotionBlurFeature::NEIGHBORS);
    g.add(&composite_pass);
}

}
