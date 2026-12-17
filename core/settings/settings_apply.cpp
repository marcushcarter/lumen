#include <core/settings/settings_apply.h>
#include <core/rendering/render_view.h>
#include <core/rendering/render_path/scene_render_path.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <algorithm>

namespace lumen {

static constexpr float DEV_LOD_BIAS = 0.25f;

void settings_detect_support(const drivers::DeviceDriverVulkan& p_dd)
{
    const auto& caps = p_dd.capabilities;
    settings_support.fsr3 = caps.upscaling.fsr3;
    settings_support.fsr4 = caps.upscaling.fsr4;
    settings_support.dlss = caps.upscaling.dlss;
    settings_support.dlss_frame_gen = caps.upscaling.dlss_frame_gen;
    settings_support.dlss_max_generated_frames = (int)caps.upscaling.dlss_max_generated_frames;
    settings_support.dlss_ray_reconstruction = caps.upscaling.dlss_ray_reconstruction;
    settings_support.xess = caps.upscaling.xess;
    settings_support.hdr = caps.presentation.hdr10;
    settings_support.reflex = caps.presentation.low_latency;
    settings_support.ray_tracing = caps.hwrt;
}

void settings_apply_view(const UserSettings& p_settings, RenderView& r_view)
{
    static_assert((int)drivers::Upscaler::FSR3 == UPSCALE_FSR3 + 1 && (int)drivers::Upscaler::XESS == UPSCALE_XESS + 1);
    const int mode = settings_get(p_settings, &UserSettings::upscale_mode);
    r_view.upscaler = mode == UPSCALE_OFF ? drivers::Upscaler::TAA : (drivers::Upscaler)(mode + 1);
    r_view.upscale_quality = (drivers::UpscaleQuality)std::clamp(settings_get(p_settings, &UserSettings::upscale_resolution), 0, (int)drivers::UpscaleQuality::COUNT - 1);
    r_view.render_scale = 1.0f;

    static constexpr float LOD_BIAS[] = { 0.5f, 0.75f, 1.0f, 1.5f, 2.0f };
    r_view.lod_bias = LOD_BIAS[std::clamp(p_settings.model_quality, 0, (int)std::size(LOD_BIAS) - 1)];

    r_view.contrast = 1.0f + ((float)p_settings.contrast - 50.0f) / 100.0f;
    r_view.motion_blur = std::clamp((float)p_settings.blur_intensity / 100.0f, 0.0f, 1.0f);
    r_view.ray_tracing = settings_support.ray_tracing && settings_get(p_settings, &UserSettings::ray_tracing) != 0;
    r_view.gi_dense = settings_get(p_settings, &UserSettings::gi_rays) != 0;

    struct ShadowTier {
        uint32_t cascade[SUN_CASCADE_COUNT];
    };
    static constexpr ShadowTier SHADOW_TIERS[] = {
        { { 2048, 2048, 2048, 2048, 2048, 2048 } },
        { { 2048, 2048, 2048, 2048, 2048, 2048 } },
        { { 2048, 2048, 2048, 2048, 2048, 2048 } },
        { { 2048, 2048, 2048, 2048, 2048, 2048 } },
        { { 2048, 2048, 2048, 2048, 2048, 2048 } },
    };
    const ShadowTier& tier = SHADOW_TIERS[std::clamp(p_settings.shadow_quality, 0, (int)std::size(SHADOW_TIERS) - 1)];
    r_view.shadow = ShadowTuning{};
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) r_view.shadow.cascade_size[c] = tier.cascade[c];
}

void settings_apply_dev(bool p_dev, RenderView& r_view)
{
    r_view.dev = p_dev;
    if (!p_dev) return;
    r_view.lod_bias = DEV_LOD_BIAS;
}

}
