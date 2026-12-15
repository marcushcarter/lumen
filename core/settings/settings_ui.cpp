#include <core/settings/settings_ui.h>
#include <imgui.h>
#include <algorithm>

namespace lumen {

static constexpr int SLIDER_MIN = 0;
static constexpr int SLIDER_MAX = 100;

static int _draw_combo(const Setting& p_setting, const UserSettings& p_settings, int p_value)
{
    const bool is_preset = p_setting.value == &UserSettings::preset;
    int next = p_value;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##value", p_setting.levels[p_value].c_str())) {
        for (int i = 0; i < (int)p_setting.levels.size(); ++i) {
            if (i != p_value && !p_setting.available(p_settings, i)) continue;
            if (is_preset && i >= (int)settings_presets.size() && i != p_value) continue;
            if (ImGui::Selectable(p_setting.levels[i].c_str(), i == p_value)) next = i;
        }
        ImGui::EndCombo();
    }
    return next;
}

static bool _window_setting(SettingValue p_value)
{
    return p_value == &UserSettings::screen_mode || p_value == &UserSettings::display || p_value == &UserSettings::vsync || p_value == &UserSettings::hdr;
}

void settings_draw(UserSettings& r_settings, bool p_editor)
{
    for (const SettingsTab& tab : settings_tabs) {
        ImGui::PushID(tab.label.c_str());
        ImGui::SeparatorText(tab.label.c_str());
        if (ImGui::BeginTable("##rows", 2)) {
            ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
            for (const Setting& s : tab.settings) {
                ImGui::PushID(s.label.c_str());
                ImGui::BeginDisabled(s.locked(r_settings) || (p_editor && _window_setting(s.value)));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(s.label.c_str());
                ImGui::TableNextColumn();
                int current = settings_get(r_settings, s.value);
                if (s.kind != SettingKind::SLIDER) current = std::clamp(current, 0, std::max(0, (int)s.levels.size() - 1));
                int next = current;
                if (s.kind == SettingKind::SLIDER) {
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    ImGui::SliderInt("##value", &next, SLIDER_MIN, SLIDER_MAX, "%d", ImGuiSliderFlags_AlwaysClamp);
                } else if (s.kind == SettingKind::TOGGLE) {
                    bool on = current != 0;
                    if (ImGui::Checkbox("##value", &on)) next = on ? 1 : 0;
                } else if (!s.levels.empty()) {
                    next = _draw_combo(s, r_settings, current);
                }
                if (next != current) settings_set(r_settings, s.value, next);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::PopID();
    }
}

}
