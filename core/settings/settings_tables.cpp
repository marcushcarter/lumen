#include <core/settings/user_settings.h>

namespace lumen {

std::vector<Preset> settings_presets = {
    { "Minimum",       { { &UserSettings::model_quality, 0 }, { &UserSettings::shadow_quality, 0 }, { &UserSettings::lighting_quality, 0 }, { &UserSettings::reflection_quality, 0 } } },
    { "Low",    { { &UserSettings::model_quality, 1 }, { &UserSettings::shadow_quality, 1 }, { &UserSettings::lighting_quality, 1 }, { &UserSettings::reflection_quality, 1 } } },
    { "Medium",      { { &UserSettings::model_quality, 2 }, { &UserSettings::shadow_quality, 2 }, { &UserSettings::lighting_quality, 2 }, { &UserSettings::reflection_quality, 2 } } },
    { "High",     { { &UserSettings::model_quality, 3 }, { &UserSettings::shadow_quality, 3 }, { &UserSettings::lighting_quality, 3 }, { &UserSettings::reflection_quality, 3 } } },
    { "Ultra", { { &UserSettings::model_quality, 4 }, { &UserSettings::shadow_quality, 4 }, { &UserSettings::lighting_quality, 4 }, { &UserSettings::reflection_quality, 4 } } },
};

static std::vector<std::string> _preset_levels()
{
    std::vector<std::string> levels;
    for (const Preset& p : settings_presets) levels.push_back(p.name);
    levels.push_back("Custom");
    return levels;
}

static bool _upscaler_supported(const UserSettings&, int p_level)
{
    switch (p_level) {
        case UPSCALE_BILINEAR: return true;
        case UPSCALE_DLSS: return settings_support.dlss;
        case UPSCALE_FSR: return settings_support.fsr;
        case UPSCALE_XESS: return settings_support.xess;
    }
    return false;
}

std::vector<SettingsTab> settings_tabs = {
    { "Video", {
        { "Screen Mode", SettingKind::CYCLE, { "Fullscreen", "Borderless", "Windowed" }, &UserSettings::screen_mode },
        { "Display", SettingKind::CYCLE, { "Primary Display" }, &UserSettings::display },
        { "Upscale Mode", SettingKind::CYCLE, { "Bilinear", "NVIDIA DLSS", "AMD FSR", "Intel XeSS" }, &UserSettings::upscale_mode, nullptr, _upscaler_supported },
        { "Upscale Resolution", SettingKind::CYCLE, { "Native", "Quality", "Balanced", "Performance", "Ultra Performance" }, &UserSettings::upscale_resolution },
        // { "NVIDIA DLSS Frame Generation", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_dlss_frame_gen, [](const UserSettings& s) { return settings_support.dlss_frame_gen && settings_get(s, &UserSettings::upscale_mode) == UPSCALE_DLSS; } },
        // { "Number of Frames Generated", SettingKind::CYCLE, { "2x", "3x", "4x" }, &UserSettings::number_of_frames_gen, [](const UserSettings& s) { return settings_get(s, &UserSettings::nvidia_dlss_frame_gen) != 0; }, [](const UserSettings&, int l) { return l + 1 <= settings_support.dlss_max_generated_frames; } },
        // { "NVIDIA DLSS Ray Reconstruction", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_ray_reconstruction, [](const UserSettings& s) { return settings_support.dlss_ray_reconstruction && settings_get(s, &UserSettings::upscale_mode) == UPSCALE_DLSS; } },
        // { "NVIDIA Reflex", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_reflex, [](const UserSettings&) { return settings_support.reflex; } },
        { "Contrast", SettingKind::SLIDER, {}, &UserSettings::contrast },
        // { "HDR", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::hdr, [](const UserSettings&) { return settings_support.hdr; } },
        { "V-Sync", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::vsync },
    } },
    { "Graphics", {
        { "Preset", SettingKind::DROPDOWN, _preset_levels(), &UserSettings::preset },
        { "Model Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::model_quality },
        // { "Texture Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::texture_quality },
        { "Ray Tracing", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::ray_tracing },
        { "Lighting Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic", "Max" }, &UserSettings::lighting_quality },
        { "Shadow Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::shadow_quality },
        { "Reflection Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::reflection_quality, [](const UserSettings& s) { return settings_get(s, &UserSettings::ray_tracing) != 0; } },
        // { "Advanced Weather Effect", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::advanced_weather_effect },
        // { "Water Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::water_quality },
        // { "Foliage Density", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::foliage_density },
        // { "Volumetric Fog Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::volumetric_fog_quality },
        // { "Effect Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::effect_quality },
        // { "Simulation Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::simulation_quality },
        // { "Post Processing Effect Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::post_proc_quality },
    } },
    { "Audio", {
        // { "Master Volume", SettingKind::SLIDER, {}, &UserSettings::master_volume },
        // { "Sound Effects Volume", SettingKind::SLIDER, {}, &UserSettings::sound_effects_volume },
        // { "Music Volume", SettingKind::SLIDER, {}, &UserSettings::music_volume },
        // { "Dialogue Volume", SettingKind::SLIDER, {}, &UserSettings::dialogue_volume },
        // { "Night Mode", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::night_mode },
    } },
    { "Input", {} },
    { "Language", {
        // { "Game Language", SettingKind::CYCLE, { "English" }, &UserSettings::game_language },
        // { "Voice Language", SettingKind::CYCLE, { "English" }, &UserSettings::voice_language },
    } },
    { "Gameplay", {} },
    { "Accessibility", {
        // { "Camera Shake Intensity", SettingKind::SLIDER, {}, &UserSettings::camera_shake_intensity },
        // { "Particle Effects Quality", SettingKind::SLIDER, {}, &UserSettings::particle_effects_quality },
        // { "Blur Intensity", SettingKind::SLIDER, {}, &UserSettings::blur_intensity },
        // { "UI Size", SettingKind::SLIDER, {}, &UserSettings::ui_size },
        // { "UI HUD Size", SettingKind::SLIDER, {}, &UserSettings::ui_hud_size },
        // { "Subtitle Font Size", SettingKind::CYCLE, { "Small", "Standard", "Large" }, &UserSettings::subtitle_font_size },
        // { "Subtitles", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::subtitles },
        // { "Display Blood", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::display_blood },
        // { "Depth Of Field", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::depth_of_field },
    } },
};

}
