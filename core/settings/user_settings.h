#pragma once
#include <core/base/error.h>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace lumen {

struct UserSettings
{
    static constexpr const char* FILE_NAME = "settings.toml";

    int screen_mode = 2;
    int display = 0;
    int upscale_mode = 0;
    int upscale_resolution = 0;
    int nvidia_dlss_frame_gen = 0;
    int number_of_frames_gen = 0;
    int nvidia_ray_reconstruction = 0;
    int nvidia_reflex = 0;
    int contrast = 50;
    int hdr = 0;
    int vsync = 1;

    int preset = 2;
    int model_quality = 2;
    int texture_quality = 0;
    int shadow_quality = 2;
    int ray_tracing = 1;
    int lighting_quality = 2;
    int reflection_quality = 0;
    int advanced_weather_effect = 0;
    int water_quality = 0;
    int foliage_density = 0;
    int volumetric_fog_quality = 0;
    int effect_quality = 0;
    int simulation_quality = 0;
    int post_proc_quality = 0;

    int master_volume = 100;
    int sound_effects_volume = 100;
    int music_volume = 100;
    int dialogue_volume = 100;
    int night_mode = 0;

    //

    int game_language = 0;
    int voice_language = 0;

    int camera_shake_intensity = 0;
    int particle_effects_quality = 100;
    int blur_intensity = 50;
    int ui_size = 100;
    int ui_hud_size = 100;
    int subtitle_font_size = 1;
    int subtitles = 0;
    int display_blood = 1;
    int depth_of_field = 1;

    Error load(const std::filesystem::path& p_path);
    Error save(const std::filesystem::path& p_path) const;

    friend bool operator==(const UserSettings&, const UserSettings&) = default;
};

using SettingValue = int UserSettings::*;

enum class SettingKind : uint8_t { CYCLE, TOGGLE, DROPDOWN, SLIDER };

struct SettingsSupport {
    bool fsr3 = false;
    bool fsr4 = false;
    bool dlss = false;
    bool dlss_frame_gen = false;
    int dlss_max_generated_frames = 0;
    bool dlss_ray_reconstruction = false;
    bool xess = false;
    bool hdr = false;
    bool reflex = false;
    bool ray_tracing = false;
};

struct Setting {
    std::string label;
    SettingKind kind;
    std::vector<std::string> levels;
    SettingValue value;
    bool (*enabled)(const UserSettings&) = nullptr;
    bool (*level_enabled)(const UserSettings&, int) = nullptr;
    int fallback = 0;

    bool available(const UserSettings& p_settings, int p_level) const;
    int available_count(const UserSettings& p_settings) const;
    bool locked(const UserSettings& p_settings) const;
};

struct SettingsTab {
    std::string label;
    std::vector<Setting> settings;
};

struct Preset {
    std::string name;
    std::vector<std::pair<SettingValue, int>> values;
};

enum UpscaleMode { UPSCALE_OFF, UPSCALE_FSR3, UPSCALE_FSR4, UPSCALE_DLSS4, UPSCALE_DLSS45, UPSCALE_XESS };

extern SettingsSupport settings_support;
extern std::vector<Preset> settings_presets;
extern std::vector<SettingsTab> settings_tabs;

Setting* settings_find(SettingValue p_value);
void settings_set(UserSettings& r_settings, SettingValue p_value, int p_level);
int settings_get(const UserSettings& p_settings, SettingValue p_value);

}
