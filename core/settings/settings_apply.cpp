#include <core/settings/settings_apply.h>
#include <core/rendering/render_view.h>
#include <core/rendering/render_path/scene_render_path.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <algorithm>

namespace lumen {

void settings_detect_support(const drivers::DeviceDriverVulkan& p_dd)
{
    const auto& caps = p_dd.capabilities;
    settings_support.dlss = caps.upscaling.dlss;
    settings_support.dlss_frame_gen = caps.upscaling.dlss_frame_gen;
    settings_support.dlss_max_generated_frames = (int)caps.upscaling.dlss_max_generated_frames;
    settings_support.dlss_ray_reconstruction = caps.upscaling.dlss_ray_reconstruction;
    settings_support.fsr = caps.upscaling.fsr;
    settings_support.xess = caps.upscaling.xess;
    settings_support.hdr = caps.presentation.hdr10;
    settings_support.reflex = caps.presentation.low_latency;
}

void settings_apply_view(const UserSettings& p_settings, RenderView& r_view)
{
    switch (p_settings.upscale_resolution) {
        case 0: r_view.render_scale = 1.0f; break;
        case 1: r_view.render_scale = 0.667f; break;
        case 2: r_view.render_scale = 0.58f; break;
        case 3: r_view.render_scale = 0.5f; break;
        case 4: r_view.render_scale = 0.333f; break;
    }

    static constexpr float LOD_BIAS[] = { 0.5f, 0.75f, 1.0f, 1.5f, 2.0f };
    r_view.lod_bias = LOD_BIAS[std::clamp(p_settings.model_quality, 0, (int)std::size(LOD_BIAS) - 1)];

    r_view.contrast = 1.0f + ((float)p_settings.contrast - 50.0f) / 100.0f;
}

void settings_apply_path(const UserSettings& p_settings, SceneRenderPath& r_path)
{
    static constexpr uint32_t PIXEL_RAYS[] = { GiFeature::PIXEL_RAYS_OFF, GiFeature::PIXEL_RAYS_1_64, GiFeature::PIXEL_RAYS_1_16, GiFeature::PIXEL_RAYS_1_8, GiFeature::PIXEL_RAYS_1_4, GiFeature::PIXEL_RAYS_1 };
    r_path.gi.pixel_rays = PIXEL_RAYS[std::clamp(p_settings.lighting_quality, 0, (int)std::size(PIXEL_RAYS) - 1)];
    r_path.gi.enabled = false;
    r_path.screen_space.gi_guide = false;
    r_path.screen_space.rf_enabled = p_settings.ray_tracing == 0 || p_settings.reflection_quality <= 2;
    r_path.screen_space.ao_enabled = p_settings.ray_tracing == 0 || p_settings.lighting_quality == 0;
}

}
