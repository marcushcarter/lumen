#include <core/settings/settings_apply.h>
#include <core/rendering/advanced_lighting.h>
#include <core/rendering/render_view.h>
#include <core/rendering/render_path/scene_render_path.h>
#include <drivers/vulkan/device_driver_vulkan.h>
#include <algorithm>

namespace lumen {

static constexpr float DEV_LOD_BIAS = 0.25f;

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

void settings_apply_path(const UserSettings&, SceneRenderPath& r_path)
{
    r_path.screen_space.gi_guide = false;
    r_path.screen_space.rf_enabled = ADVANCED_LIGHTING;
    r_path.screen_space.ao_enabled = true;
    r_path.screen_space.ao_slices = 2u;
    r_path.screen_space.ao_steps = 4u;
    r_path.surfels.pixel_rays = true;
    r_path.surfels.pixel_stride_x = 2u;
    r_path.surfels.pixel_stride_y = 2u;
    r_path.surfels.gi_filter_count = 3u;
    r_path.surfels.ray_budget_scale = 0.75f;
}

void settings_apply_dev(bool p_dev, RenderView& r_view, SceneRenderPath* r_path)
{
    r_view.dev = p_dev;
    if (!p_dev) return;
    r_view.lod_bias = DEV_LOD_BIAS;
    if (!r_path) return;
    r_path->screen_space.rf_enabled = false;
    r_path->screen_space.ao_enabled = false;
    r_path->screen_space.gi_guide = false;
}

}
