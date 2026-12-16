#include <core/settings/user_settings.h>
#include <iterator>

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

static constexpr bool UPSCALER_IMPLEMENTED[] = { true, true, false, false, false, false };
static constexpr bool RAY_RECONSTRUCTION_IMPLEMENTED = false;
static constexpr bool FRAME_GEN_IMPLEMENTED = false;
static constexpr bool REFLEX_IMPLEMENTED = false;

static bool _upscaler_supported(const UserSettings&, int p_level)
{
    if (p_level < 0 || p_level >= (int)std::size(UPSCALER_IMPLEMENTED) || !UPSCALER_IMPLEMENTED[p_level]) return false;
    switch (p_level) {
        case UPSCALE_OFF: return true;
        case UPSCALE_FSR3: return settings_support.fsr3;
        case UPSCALE_FSR4: return settings_support.fsr4;
        case UPSCALE_DLSS4:
        case UPSCALE_DLSS45: return settings_support.dlss;
        case UPSCALE_XESS: return settings_support.xess;
    }
    return false;
}

static bool _dlss_active(const UserSettings& p_settings)
{
    const int mode = settings_get(p_settings, &UserSettings::upscale_mode);
    return mode == UPSCALE_DLSS4 || mode == UPSCALE_DLSS45;
}

std::vector<SettingsTab> settings_tabs = {
    { "Video", {
        { "Screen Mode", SettingKind::CYCLE, { "Fullscreen", "Borderless", "Windowed" }, &UserSettings::screen_mode },
        { "Display", SettingKind::CYCLE, { "Primary Display" }, &UserSettings::display },
        { "Upscale Mode", SettingKind::CYCLE, { "Off", "AMD FSR 3.1", "AMD FSR 4", "NVIDIA DLSS 4", "NVIDIA DLSS 4.5", "Intel XeSS" }, &UserSettings::upscale_mode, nullptr, _upscaler_supported, UPSCALE_OFF },
        { "Upscale Resolution", SettingKind::CYCLE, { "Native AA", "Quality", "Balanced", "Performance", "Ultra Performance" }, &UserSettings::upscale_resolution },
        { "NVIDIA DLSS Ray Reconstruction", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_ray_reconstruction, [](const UserSettings& s) { return RAY_RECONSTRUCTION_IMPLEMENTED && settings_support.dlss_ray_reconstruction && _dlss_active(s); } },
        { "NVIDIA DLSS Frame Generation", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_dlss_frame_gen, [](const UserSettings& s) { return FRAME_GEN_IMPLEMENTED && settings_support.dlss_frame_gen && _dlss_active(s); } },
        { "Number of Frames Generated", SettingKind::CYCLE, { "2x", "3x", "4x", "5x", "6x" }, &UserSettings::number_of_frames_gen, [](const UserSettings& s) { return settings_get(s, &UserSettings::nvidia_dlss_frame_gen) != 0; }, [](const UserSettings&, int l) { return l + 1 <= settings_support.dlss_max_generated_frames; } },
        { "NVIDIA Reflex", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_reflex, [](const UserSettings&) { return REFLEX_IMPLEMENTED && settings_support.reflex; } },
        { "Contrast", SettingKind::SLIDER, {}, &UserSettings::contrast },
        { "HDR", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::hdr, [](const UserSettings&) { return settings_support.hdr; } },
        { "V-Sync", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::vsync },
    } },
    { "Graphics", {
        { "Preset", SettingKind::DROPDOWN, _preset_levels(), &UserSettings::preset },
        { "Ray Tracing", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::ray_tracing, [](const UserSettings&) { return settings_support.ray_tracing; } },
        { "Model Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::model_quality },
        // { "Texture Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::texture_quality },
        { "Shadow Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::shadow_quality },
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
        { "Blur Intensity", SettingKind::SLIDER, {}, &UserSettings::blur_intensity },
        // { "UI Size", SettingKind::SLIDER, {}, &UserSettings::ui_size },
        // { "UI HUD Size", SettingKind::SLIDER, {}, &UserSettings::ui_hud_size },
        // { "Subtitle Font Size", SettingKind::CYCLE, { "Small", "Standard", "Large" }, &UserSettings::subtitle_font_size },
        // { "Subtitles", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::subtitles },
        // { "Display Blood", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::display_blood },
        // { "Depth Of Field", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::depth_of_field },
    } },
};

}
