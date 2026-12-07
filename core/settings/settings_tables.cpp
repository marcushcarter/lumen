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

std::vector<SettingsTab> settings_tabs = {
    { "Video", {
        { "Screen Mode", SettingKind::CYCLE, { "Fullscreen", "Borderless", "Windowed" }, &UserSettings::screen_mode },
        { "Display", SettingKind::CYCLE, { "Primary Display" }, &UserSettings::display },
        { "Upscale Mode", SettingKind::CYCLE, { "Bilinear" }, &UserSettings::upscale_mode },
        { "Upscale Resolution", SettingKind::CYCLE, { "Native", "Quality", "Balanced", "Performance", "Ultra Performance" }, &UserSettings::upscale_resolution },
        { "NVIDIA DLSS Frame Generation", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_dlss_frame_gen },
        { "Number of Frames Generated", SettingKind::TOGGLE, { "2" }, &UserSettings::number_of_frames_gen },
        { "NVIDIA DLSS ray Reconstruction", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_ray_reconstruction},
        { "NVIDIA Reflex", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::nvidia_reflex},
        { "Contrast", SettingKind::SLIDER, {}, &UserSettings::contrast },
        { "HDR", SettingKind::TOGGLE, { "Off" }, &UserSettings::hdr },
        { "V-Sync", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::vsync },
    } },
    { "Graphics", {
        { "Preset", SettingKind::DROPDOWN, _preset_levels(), &UserSettings::preset },
        { "Model Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::model_quality },
        { "Texture Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::texture_quality },
        { "Shadow Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::shadow_quality },
        { "Ray Tracing", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::ray_tracing },
        { "Lighting Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic", "Max" }, &UserSettings::lighting_quality },
        { "Reflection Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::reflection_quality },
        { "Advanced Weather Effect", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::advanced_weather_effect },
        { "Water Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::water_quality },
        { "Foliage Density", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::foliage_density },
        { "Volumetric Fog Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::volumetric_fog_quality },
        { "Effect Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::effect_quality },
        { "Simulation Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::simulation_quality },
        { "Post Processing Effect Quality", SettingKind::CYCLE, { "Low", "Medium", "High", "Ultra", "Cinematic" }, &UserSettings::post_proc_quality },
    } },
    { "Audio", {
        { "Master Volume", SettingKind::SLIDER, {}, &UserSettings::master_volume },
        { "Sound Effects Volume", SettingKind::SLIDER, {}, &UserSettings::sound_effects_volume },
        { "Music Volume", SettingKind::SLIDER, {}, &UserSettings::music_volume },
        { "Dialogue Volume", SettingKind::SLIDER, {}, &UserSettings::dialogue_volume },
        { "Night Mode", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::night_mode },
    } },
    { "Input", {} },
    { "Language", {
        { "Game Language", SettingKind::CYCLE, { "English" }, &UserSettings::game_language },
        { "Voice Language", SettingKind::CYCLE, { "English" }, &UserSettings::voice_language },
    } },
    { "Gameplay", {} },
    { "Accessibility", {
        { "Camera Shake Intensity", SettingKind::SLIDER, {}, &UserSettings::camera_shake_intensity },
        { "Particle Effects Quality", SettingKind::SLIDER, {}, &UserSettings::particle_effects_quality },
        { "Blur Intensity", SettingKind::SLIDER, {}, &UserSettings::blur_intensity },
        { "UI Size", SettingKind::SLIDER, {}, &UserSettings::ui_size },
        { "UI HUD Size", SettingKind::SLIDER, {}, &UserSettings::ui_hud_size },
        { "Subtitle Font Size", SettingKind::CYCLE, { "Small", "Standard", "Large" }, &UserSettings::subtitle_font_size },
        { "Subtitles", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::subtitles },
        { "Display Blood", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::display_blood },
        { "Depth Of Field", SettingKind::TOGGLE, { "Off", "On" }, &UserSettings::depth_of_field },
    } },
};

}
