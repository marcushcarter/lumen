#include <core/settings/user_settings.h>
#include <core/io/file_io.h>
#include <toml++/toml.hpp>
#include <algorithm>
#include <sstream>

namespace lumen {

static constexpr int SLIDER_MIN = 0;
static constexpr int SLIDER_MAX = 100;
static constexpr const char* SAVED_TAB = "Video";

SettingsSupport settings_support;

bool Setting::available(const UserSettings& p_settings, int p_level) const
{
    if (p_level < 0 || p_level >= (int)levels.size()) return false;
    return !level_enabled || level_enabled(p_settings, p_level);
}

int Setting::available_count(const UserSettings& p_settings) const
{
    int count = 0;
    for (int i = 0; i < (int)levels.size(); ++i) count += available(p_settings, i);
    return count;
}

bool Setting::locked(const UserSettings& p_settings) const
{
    if (enabled && !enabled(p_settings)) return true;
    return kind != SettingKind::SLIDER && available_count(p_settings) <= 1;
}

int settings_get(const UserSettings& p_settings, SettingValue p_value)
{
    const int raw = p_settings.*p_value;
    const Setting* s = settings_find(p_value);
    if (!s || s->kind == SettingKind::SLIDER) return raw;
    if (s->enabled && !s->enabled(p_settings)) return 0;
    if (s->available(p_settings, raw)) return raw;
    if (s->available(p_settings, s->fallback)) return s->fallback;
    for (int i = 0; i < (int)s->levels.size(); ++i) {
        if (s->available(p_settings, i)) return i;
    }
    return 0;
}

Setting* settings_find(SettingValue p_value)
{
    for (SettingsTab& tab : settings_tabs) {
        for (Setting& s : tab.settings) {
            if (s.value == p_value) return &s;
        }
    }
    return nullptr;
}

static bool _preset_matches(const UserSettings& p_settings, int p_preset)
{
    if (p_preset < 0 || p_preset >= (int)settings_presets.size()) return false;
    for (const auto& [value, level] : settings_presets[p_preset].values) {
        if (p_settings.*value != level) return false;
    }
    return true;
}

static void _refresh_preset(UserSettings& r_settings)
{
    if (_preset_matches(r_settings, r_settings.preset)) return;
    r_settings.preset = (int)settings_presets.size();
    for (int i = 0; i < (int)settings_presets.size(); ++i) {
        if (_preset_matches(r_settings, i)) {
            r_settings.preset = i;
            return;
        }
    }
}

void settings_set(UserSettings& r_settings, SettingValue p_value, int p_level)
{
    if (p_value == &UserSettings::preset) {
        if (p_level < 0 || p_level >= (int)settings_presets.size()) return;
        for (const auto& [value, level] : settings_presets[p_level].values) r_settings.*value = level;
        r_settings.preset = p_level;
        return;
    }
    r_settings.*p_value = p_level;
    _refresh_preset(r_settings);
}

Error UserSettings::load(const std::filesystem::path& p_path)
{
    using enum Error;
    toml::table tbl;
    try { tbl = toml::parse_file(p_path.string()); }
    catch (const toml::parse_error&) { return FAILED; }

    for (const SettingsTab& tab : settings_tabs) {
        if (tab.label != SAVED_TAB) continue;
        for (const Setting& s : tab.settings) {
            const toml::node_view<toml::node> node = tbl[tab.label][s.label];
            if (s.kind == SettingKind::SLIDER) {
                if (const std::optional<int64_t> n = node.value<int64_t>()) this->*s.value = (int)std::clamp<int64_t>(*n, SLIDER_MIN, SLIDER_MAX);
                continue;
            }
            const std::optional<std::string> name = node.value<std::string>();
            if (!name) continue;
            const auto it = std::find(s.levels.begin(), s.levels.end(), *name);
            if (it != s.levels.end()) this->*s.value = (int)(it - s.levels.begin());
        }
    }
    _refresh_preset(*this);
    return OK;
}

Error UserSettings::save(const std::filesystem::path& p_path) const
{
    using enum Error;
    toml::table tbl;
    for (const SettingsTab& tab : settings_tabs) {
        if (tab.label != SAVED_TAB) continue;
        toml::table section;
        for (const Setting& s : tab.settings) {
            const int v = this->*s.value;
            if (s.kind == SettingKind::SLIDER) section.insert_or_assign(s.label, (int64_t)v);
            else if (v >= 0 && v < (int)s.levels.size()) section.insert_or_assign(s.label, s.levels[v]);
        }
        tbl.insert_or_assign(tab.label, std::move(section));
    }
    std::ostringstream ss;
    ss << tbl;
    return write_file_atomic(p_path, ss.str()) ? OK : FAILED;
}

}
