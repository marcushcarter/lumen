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

    struct ShadowTier {
        uint32_t player;
        uint32_t cascade[SUN_CASCADE_COUNT];
        float far_split;
        uint32_t heightfield;
    };
    static constexpr ShadowTier SHADOW_TIERS[] = {
        { 512, { 1024, 1024, 0 }, 60.0f, 512 },
        { 1024, { 2048, 2048, 0 }, 80.0f, 1024 },
        { 1024, { 2048, 2048, 0 }, 80.0f, 1024 },
        { 2048, { 2048, 4096, 2048 }, 80.0f, 1024 },
        { 2048, { 2048, 4096, 2048 }, 80.0f, 1024 },
    };
    const ShadowTier& tier = SHADOW_TIERS[std::clamp(p_settings.shadow_quality, 0, (int)std::size(SHADOW_TIERS) - 1)];
    r_view.shadow = ShadowTuning{};
    r_view.shadow.player_size = tier.player;
    for (uint32_t c = 0; c < SUN_CASCADE_COUNT; c++) r_view.shadow.cascade_size[c] = tier.cascade[c];
    r_view.shadow.splits[1] = tier.far_split;
    r_view.shadow.heightfield_size = tier.heightfield;
}

void settings_apply_path(const UserSettings& p_settings, SceneRenderPath& r_path)
{
    r_path.screen_space.gi_guide = false;
    r_path.screen_space.rf_enabled = p_settings.ray_tracing == 0 || settings_get(p_settings, &UserSettings::reflection_quality) <= 2;
    const int lighting = settings_get(p_settings, &UserSettings::lighting_quality);
    r_path.screen_space.ao_enabled = true;
    r_path.screen_space.ao_slices = lighting >= 4 ? 3u : lighting >= 2 ? 2u : 1u;
    r_path.screen_space.ao_steps = lighting >= 4 ? 6u : lighting >= 2 ? 4u : 3u;
    r_path.surfels.pixel_rays = p_settings.ray_tracing != 0 && lighting > 0;
    r_path.surfels.long_rays = lighting == 2 || lighting >= 4;
    r_path.surfels.pixel_stride_x = lighting >= 3 ? 2u : 4u;
    r_path.surfels.pixel_stride_y = lighting >= 5 ? 1u : lighting >= 3 ? 2u : 4u;
    r_path.surfels.gi_filter_count = lighting >= 5 ? 4u : lighting >= 3 || !r_path.surfels.pixel_rays ? 3u : 2u;
    r_path.surfels.ray_budget_scale = lighting >= 5 || !r_path.surfels.pixel_rays ? 1.0f : lighting < 3 ? 0.5f : 0.75f;
}

}
