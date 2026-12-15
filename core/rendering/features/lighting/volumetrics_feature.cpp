#include <core/rendering/features/lighting/volumetrics_feature.h>
#include <core/rendering/features/lighting/sun_shadow_feature.h>
#include <core/rendering/frame_data.h>
#include <algorithm>
#include <cmath>

namespace lumen {

static constexpr VkPipelineStageFlags2 COMPUTE = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
static constexpr const char* INJECT_NAMES[2] = { "FogInject", "FogInjectPrev" };
static constexpr const char* HISTORY_COLOR_NAMES[2] = { "CloudHistory", "CloudHistoryPrev" };
static constexpr const char* HISTORY_DEPTH_NAMES[2] = { "CloudHistoryDepth", "CloudHistoryDepthPrev" };

enum NoiseStage : uint32_t {
    NOISE_SHAPE,
    NOISE_DETAIL,
    NOISE_WEATHER,
};

static void _read(RenderGraph::Builder& b, const char* p_name)
{
    b.read_image(p_name, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, COMPUTE, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

static void _write(RenderGraph::Builder& b, const char* p_name)
{
    b.write_image(p_name, VK_IMAGE_LAYOUT_GENERAL, COMPUTE, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

static uint32_t _groups(uint32_t p_size, uint32_t p_local = 8)
{
    return (p_size + p_local - 1) / p_local;
}

VolumetricsFeature::Image VolumetricsFeature::_make(const char* p_name, VkFormat p_format, uint32_t p_w, uint32_t p_h, uint32_t p_d)
{
    drivers::DeviceDriverVulkan::ImageCreateInfo ci{};
    ci.name = p_name;
    ci.format = p_format;
    ci.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.sizing = drivers::DeviceDriverVulkan::ImageCreateInfo::Sizing::FIXED;
    ci.fixed_width = p_w;
    ci.fixed_height = p_h;
    ci.depth = p_d;
    ci.pool = ctx->dd->image_persistent_pool;
    return ctx->dd->image_create_dedicated(ci, { p_w, p_h });
}

void VolumetricsFeature::_create_passes()
{
    noise_pass.name = "CloudNoise";
    noise_pass.category = PASS_CATEGORY_LIGHTING;
    noise_pass.never_cull = true;
    noise_pass.setup = [](RenderGraph::Builder& b) {
        _write(b, "VolShape");
        _write(b, "VolDetail");
        _write(b, "VolWeather");
    };
    noise_pass.execute = [this](RenderGraph::CommandList& cl) {
        struct Push {
            uint32_t stage;
            uint32_t out_slot;
            uint32_t size;
        } pc{};
        cl.dd->command_bind_pipeline(cl.cmd, noise_pipe);
        const auto run = [&](uint32_t p_stage, const Image& p_img, uint32_t p_size, uint32_t p_depth, const char* p_name) {
            pc.stage = p_stage;
            pc.out_slot = p_img.bindless_storage;
            pc.size = p_size;
            cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
            cl.dispatch(p_name, _groups(p_size), _groups(p_size), p_depth);
        };
        run(NOISE_SHAPE, shape, SHAPE_SIZE, SHAPE_SIZE, "Cloud shape noise");
        run(NOISE_DETAIL, detail, DETAIL_SIZE, DETAIL_SIZE, "Cloud detail noise");
        run(NOISE_WEATHER, weather, WEATHER_SIZE, 1, "Cloud weather");
        noise_ready = true;
    };

    shadow_pass.name = "CloudShadow";
    shadow_pass.category = PASS_CATEGORY_LIGHTING;
    shadow_pass.never_cull = true;
    shadow_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        _read(b, "VolShape");
        _read(b, "VolWeather");
        _write(b, "CloudShadow");
    };
    shadow_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* light = cl.graph->buffer("DirectLight");
        if (!light) return;
        struct Push {
            VkDeviceAddress light;
            uint32_t out_slot;
            uint32_t size;
        } pc{ light->device_address, cloud_shadow.bindless_storage, SHADOW_SIZE };
        cl.dd->command_bind_pipeline(cl.cmd, shadow_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Cloud shadow", _groups(SHADOW_SIZE), _groups(SHADOW_SIZE), 1);
    };

    inject_pass.name = "FogInject";
    inject_pass.category = PASS_CATEGORY_LIGHTING;
    inject_pass.never_cull = true;
    inject_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        SunShadowFeature::read(b);
        _read(b, "VolDetail");
        if (b.graph->image_resource("CloudShadow")) _read(b, "CloudShadow");
        _read(b, INJECT_NAMES[1]);
        _write(b, INJECT_NAMES[0]);
    };
    inject_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* cam = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* out = cl.graph->image(INJECT_NAMES[0]);
        auto* prev = cl.graph->image(INJECT_NAMES[1]);
        if (!cam || !light || !out || !prev) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            VkDeviceAddress shadows;
            float prev_camera[3];
            uint32_t frame;
            uint32_t out_slot;
            uint32_t history_index;
            uint32_t history_valid;
        } pc{};
        pc.camera = cam->device_address;
        pc.light = light->device_address;
        pc.shadows = SunShadowFeature::address(cl);
        pc.prev_camera[0] = prev_camera.x;
        pc.prev_camera[1] = prev_camera.y;
        pc.prev_camera[2] = prev_camera.z;
        pc.frame = frame;
        pc.out_slot = out->bindless_storage;
        pc.history_index = prev->bindless_sampled;
        pc.history_valid = inject_valid && ctx->frame->hiz_history_valid ? 1u : 0u;
        cl.dd->command_bind_pipeline(cl.cmd, inject_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Fog inject", _groups(FROXEL_X, 4), _groups(FROXEL_Y, 4), _groups(FROXEL_Z, 4));
        inject_written = true;
    };

    integrate_pass.name = "FogIntegrate";
    integrate_pass.category = PASS_CATEGORY_LIGHTING;
    integrate_pass.never_cull = true;
    integrate_pass.setup = [](RenderGraph::Builder& b) {
        _read(b, INJECT_NAMES[0]);
        _write(b, "FogVolume");
    };
    integrate_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* in = cl.graph->image(INJECT_NAMES[0]);
        if (!in) return;
        struct Push {
            uint32_t in_index;
            uint32_t out_slot;
        } pc{ in->bindless_sampled, fog_volume.bindless_storage };
        cl.dd->command_bind_pipeline(cl.cmd, integrate_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Fog integrate", _groups(FROXEL_X), _groups(FROXEL_Y), 1);
    };

    cloud_pass.name = "Clouds";
    cloud_pass.category = PASS_CATEGORY_LIGHTING;
    cloud_pass.never_cull = true;
    cloud_pass.setup = [](RenderGraph::Builder& b) {
        b.read_buffer("Camera", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        b.read_buffer("DirectLight", COMPUTE, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
        _read(b, "G_Depth");
        _read(b, "VolShape");
        _read(b, "VolDetail");
        _read(b, "VolWeather");
        _read(b, HISTORY_COLOR_NAMES[1]);
        _read(b, HISTORY_DEPTH_NAMES[1]);
        _write(b, HISTORY_COLOR_NAMES[0]);
        _write(b, HISTORY_DEPTH_NAMES[0]);
        _write(b, "CloudColor");
        _write(b, "CloudDepth");
    };
    cloud_pass.execute = [this](RenderGraph::CommandList& cl) {
        auto* cam = cl.graph->buffer("Camera");
        auto* light = cl.graph->buffer("DirectLight");
        auto* depth = cl.graph->image("G_Depth");
        auto* color = cl.graph->image("CloudColor");
        auto* dist = cl.graph->image("CloudDepth");
        auto* hist_color = cl.graph->image(HISTORY_COLOR_NAMES[0]);
        auto* hist_dist = cl.graph->image(HISTORY_DEPTH_NAMES[0]);
        auto* prev_color = cl.graph->image(HISTORY_COLOR_NAMES[1]);
        auto* prev_dist = cl.graph->image(HISTORY_DEPTH_NAMES[1]);
        if (!cam || !light || !depth || !color || !dist || !hist_color || !hist_dist || !prev_color || !prev_dist) return;
        struct Push {
            VkDeviceAddress camera;
            VkDeviceAddress light;
            uint32_t depth_index;
            uint32_t prev_color;
            uint32_t prev_depth;
            uint32_t out_color;
            uint32_t out_depth;
            uint32_t history_color;
            uint32_t history_depth;
            uint32_t width;
            uint32_t height;
            uint32_t full_width;
            uint32_t full_height;
            uint32_t frame;
            uint32_t history_valid;
        } pc{};
        pc.camera = cam->device_address;
        pc.light = light->device_address;
        pc.depth_index = depth->bindless_sampled;
        pc.prev_color = prev_color->bindless_sampled;
        pc.prev_depth = prev_dist->bindless_sampled;
        pc.out_color = color->bindless_storage;
        pc.out_depth = dist->bindless_storage;
        pc.history_color = hist_color->bindless_storage;
        pc.history_depth = hist_dist->bindless_storage;
        pc.width = color->extent.width;
        pc.height = color->extent.height;
        pc.full_width = depth->extent.width;
        pc.full_height = depth->extent.height;
        pc.frame = frame;
        pc.history_valid = cloud_valid && ctx->frame->hiz_history_valid ? 1u : 0u;
        cl.dd->command_bind_pipeline(cl.cmd, cloud_pipe);
        cl.dd->command_bind_push_constants(cl.cmd, sizeof(pc), &pc);
        cl.dispatch("Clouds", _groups(pc.width), _groups(pc.height), 1);
        cloud_written = true;
    };
}

void VolumetricsFeature::_clouds_fit(RenderGraph& g)
{
    const uint32_t w = (g.width + CLOUD_SCALE - 1) / CLOUD_SCALE;
    const uint32_t h = (g.height + CLOUD_SCALE - 1) / CLOUD_SCALE;
    if (cloud_color.image && cloud_color.extent.width == w && cloud_color.extent.height == h) return;
    for (Image* img : { &cloud_color, &cloud_depth, &history_color[0], &history_color[1], &history_depth[0], &history_depth[1] }) {
        if (img->image) retired.emplace_back(g.epoch, std::move(*img));
        *img = {};
    }
    cloud_color = _make("cloud_color", VK_FORMAT_R16G16B16A16_SFLOAT, w, h, 1);
    cloud_depth = _make("cloud_depth", VK_FORMAT_R32_SFLOAT, w, h, 1);
    for (uint32_t i = 0; i < 2; i++) {
        history_color[i] = _make("cloud_history", VK_FORMAT_R16G16B16A16_SFLOAT, w, h, 1);
        history_depth[i] = _make("cloud_history_depth", VK_FORMAT_R32_SFLOAT, w, h, 1);
    }
    cloud_written = cloud_valid = false;
}

void VolumetricsFeature::_collect(uint64_t p_epoch, bool p_all)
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

void VolumetricsFeature::_publish(bool p_fog, bool p_clouds)
{
    FrameData& f = *ctx->frame;
    DirectLight& light = f.direct_light;
    const EnvironmentSettings& env = f.environment;
    const bool any = p_fog || p_clouds;
    light.noise_shape = any ? shape.bindless_sampled : UINT32_MAX;
    light.noise_detail = any ? detail.bindless_sampled : UINT32_MAX;
    light.noise_weather = any ? weather.bindless_sampled : UINT32_MAX;
    light.noise_sampler = any ? wrap_sampler.bindless_sampler : UINT32_MAX;
    light.fog_volume = p_fog ? fog_volume.bindless_sampled : UINT32_MAX;
    light.cloud_color = p_clouds ? cloud_color.bindless_sampled : UINT32_MAX;
    light.cloud_depth = p_clouds ? cloud_depth.bindless_sampled : UINT32_MAX;
    light.cloud_shadow = p_clouds ? cloud_shadow.bindless_sampled : UINT32_MAX;
    light.fog_params = vec4(std::max(env.fog_density, 0.0f), env.fog_height, std::max(env.fog_falloff, 0.0f), std::clamp(env.fog_anisotropy, -0.95f, 0.95f));
    light.fog_params2 = vec4(FROXEL_FAR, std::clamp(env.fog_noise, 0.0f, 1.0f), p_fog ? 1.0f : 0.0f, 0.0f);
    const float bottom = std::max(env.cloud_bottom, 0.0f);
    light.cloud_params = vec4(bottom, bottom + std::max(env.cloud_thickness, 10.0f), std::clamp(env.cloud_coverage, 0.0f, 1.0f), std::max(env.cloud_density, 0.0f));
    light.cloud_wind = vec4((float)wind_offset.x, (float)wind_offset.y, 0.0f, 0.0f);
    const float texel = CLOUD_SHADOW_EXTENT / (float)SHADOW_SIZE;
    const vec3 cam = vec3(f.camera.position);
    light.cloud_shadow_rect = vec4(std::floor(cam.x / texel) * texel, std::floor(cam.z / texel) * texel, CLOUD_SHADOW_EXTENT, 0.0f);
}

Error VolumetricsFeature::create_resources()
{
    using enum Error;
    drivers::DeviceDriverVulkan::SamplerCreateInfo sci{};
    sci.filter = VK_FILTER_LINEAR;
    sci.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.address_mode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.name = "volumetrics_wrap";
    wrap_sampler = ctx->dd->sampler_create(sci);
    LUMEN_ERR_FAIL_COND_V(wrap_sampler.bindless_sampler == UINT32_MAX, FAILED);

    shape = _make("cloud_shape", VK_FORMAT_R8G8B8A8_UNORM, SHAPE_SIZE, SHAPE_SIZE, SHAPE_SIZE);
    detail = _make("cloud_detail", VK_FORMAT_R8G8B8A8_UNORM, DETAIL_SIZE, DETAIL_SIZE, DETAIL_SIZE);
    weather = _make("cloud_weather", VK_FORMAT_R8G8B8A8_UNORM, WEATHER_SIZE, WEATHER_SIZE, 1);
    cloud_shadow = _make("cloud_shadow", VK_FORMAT_R32_SFLOAT, SHADOW_SIZE, SHADOW_SIZE, 1);
    fog_volume = _make("fog_volume", VK_FORMAT_R16G16B16A16_SFLOAT, FROXEL_X, FROXEL_Y, FROXEL_Z);
    for (Image& img : inject) img = _make("fog_inject", VK_FORMAT_R32G32B32A32_SFLOAT, FROXEL_X, FROXEL_Y, FROXEL_Z);
    LUMEN_ERR_FAIL_COND_V(!shape.image || !detail.image || !weather.image || !cloud_shadow.image || !fog_volume.image || !inject[0].image || !inject[1].image, FAILED);
    noise_ready = inject_written = inject_valid = cloud_written = cloud_valid = false;
    _create_passes();
    return OK;
}

Error VolumetricsFeature::create_pipelines()
{
    noise_pipe = _compute_pipeline(L"SHADERS_LIGHTING_CLOUD_NOISE_COMP", "lighting/cloud_noise.comp");
    shadow_pipe = _compute_pipeline(L"SHADERS_LIGHTING_CLOUD_SHADOW_COMP", "lighting/cloud_shadow.comp");
    inject_pipe = _compute_pipeline(L"SHADERS_LIGHTING_FOG_INJECT_COMP", "lighting/fog_inject.comp");
    integrate_pipe = _compute_pipeline(L"SHADERS_LIGHTING_FOG_INTEGRATE_COMP", "lighting/fog_integrate.comp");
    cloud_pipe = _compute_pipeline(L"SHADERS_LIGHTING_CLOUD_TRACE_COMP", "lighting/cloud_trace.comp");
    return Error::OK;
}

void VolumetricsFeature::destroy_resources()
{
    for (drivers::DeviceDriverVulkan::Pipeline* p : { &noise_pipe, &shadow_pipe, &inject_pipe, &integrate_pipe, &cloud_pipe }) {
        ctx->dd->pipeline_free(*p);
        *p = {};
    }
    _collect(0, true);
    for (Image* img : { &shape, &detail, &weather, &cloud_shadow, &fog_volume, &inject[0], &inject[1], &cloud_color, &cloud_depth, &history_color[0], &history_color[1], &history_depth[0], &history_depth[1] }) {
        if (img->image) ctx->dd->image_free(*img);
        *img = {};
    }
    ctx->dd->sampler_free(wrap_sampler);
    noise_ready = inject_written = inject_valid = cloud_written = cloud_valid = false;
}

void VolumetricsFeature::build(RenderGraph& g)
{
    FrameData* f = ctx->frame;
    if (!f) return;
    const EnvironmentSettings& env = f->environment;
    const bool ready = enabled && !f->dev && f->lit && f->direct_light.transmittance_lut != UINT32_MAX && g.width != 0 && g.height != 0 && noise_pipe.pipeline && shadow_pipe.pipeline && inject_pipe.pipeline && integrate_pipe.pipeline && cloud_pipe.pipeline && shape.image;
    const bool fog = ready && env.fog && env.fog_density > 0.0f;
    const bool clouds = ready && env.clouds && env.cloud_coverage > 0.0f && env.cloud_density > 0.0f && g.image_resource("G_Depth");

    const auto now = std::chrono::steady_clock::now();
    const double dt = time_valid ? std::clamp(std::chrono::duration<double>(now - last_time).count(), 0.0, 0.1) : 0.0;
    last_time = now;
    time_valid = true;
    const double heading = (double)env.wind_heading * 0.017453292519943295;
    wind_offset += glm::dvec2(std::sin(heading), std::cos(heading)) * ((double)std::max(env.wind_speed, 0.0f) * dt);
    wind_offset = glm::dvec2(std::fmod(wind_offset.x, WIND_WRAP), std::fmod(wind_offset.y, WIND_WRAP));

    if (!fog && !clouds) {
        _publish(false, false);
        inject_written = cloud_written = false;
        return;
    }
    _collect(g.epoch, false);
    if (clouds) _clouds_fit(g);
    if (clouds && !cloud_color.image) {
        _publish(false, false);
        return;
    }

    inject_valid = inject_written;
    cloud_valid = cloud_written;
    inject_written = cloud_written = false;
    parity ^= 1u;
    frame++;
    prev_camera = camera;
    camera = vec3(f->camera.position);
    _publish(fog, clouds);

    const VkImageLayout READ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAccessFlags2 SAMPLED = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
    g.import_image("VolShape", &shape, READ, COMPUTE, SAMPLED, true);
    g.import_image("VolDetail", &detail, READ, COMPUTE, SAMPLED, true);
    g.import_image("VolWeather", &weather, READ, COMPUTE, SAMPLED, true);
    if (!noise_ready) g.add(&noise_pass);
    if (clouds) {
        g.import_image("CloudShadow", &cloud_shadow, READ, COMPUTE, SAMPLED, true);
        g.import_image("CloudColor", &cloud_color, READ, COMPUTE, SAMPLED, true);
        g.import_image("CloudDepth", &cloud_depth, READ, COMPUTE, SAMPLED, true);
        for (uint32_t i = 0; i < 2; i++) {
            g.import_image(HISTORY_COLOR_NAMES[i], &history_color[parity ^ i], READ, COMPUTE, SAMPLED, true);
            g.import_image(HISTORY_DEPTH_NAMES[i], &history_depth[parity ^ i], READ, COMPUTE, SAMPLED, true);
        }
        g.add(&shadow_pass);
        g.add(&cloud_pass);
    } else {
        cloud_valid = false;
    }
    if (fog) {
        for (uint32_t i = 0; i < 2; i++) g.import_image(INJECT_NAMES[i], &inject[parity ^ i], READ, COMPUTE, SAMPLED, true);
        g.import_image("FogVolume", &fog_volume, READ, COMPUTE, SAMPLED, true);
        g.add(&inject_pass);
        g.add(&integrate_pass);
    } else {
        inject_valid = false;
    }
}

}
