#include <game/application/settings_menu.h>
#include <core/base/error.h>
#include <imgui.h>
#include <algorithm>

namespace lumen {

static constexpr float DOT_RADIUS = 2.5f;
static constexpr float DOT_SPACING = 9.0f;
static constexpr float DOT_AREA = 8.0f;
static constexpr float SLIDER_NUMBER_WIDTH = 36.0f;
static constexpr int SLIDER_MIN = 0;
static constexpr int SLIDER_MAX = 100;

static int _draw_cycle(const std::vector<std::string>& p_levels, int p_value)
{
    const int count = (int)p_levels.size();
    const float arrow = ImGui::GetFrameHeight();
    const float height = ImGui::GetFrameHeight() + DOT_AREA;
    const float middle = std::max(1.0f, ImGui::GetContentRegionAvail().x - arrow * 2.0f);
    int next = p_value;

    if (ImGui::ArrowButton("##prev", ImGuiDir_Left)) next = (p_value + count - 1) % count;
    ImGui::SameLine(0.0f, 0.0f);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##value", ImVec2(middle, height))) next = (p_value + 1) % count;
    const bool hovered = ImGui::IsItemHovered();
    ImGui::SameLine(0.0f, 0.0f);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) next = (p_value + 1) % count;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered) dl->AddRectFilled(pos, ImVec2(pos.x + middle, pos.y + height), ImGui::GetColorU32(ImGuiCol_FrameBgHovered));

    const char* text = p_levels[p_value].c_str();
    const ImVec2 text_size = ImGui::CalcTextSize(text);
    const float center = pos.x + middle * 0.5f;
    dl->AddText(ImVec2(center - text_size.x * 0.5f, pos.y + ImGui::GetStyle().FramePadding.y), ImGui::GetColorU32(ImGuiCol_Text), text);

    const float dot_y = pos.y + ImGui::GetFrameHeight() + DOT_AREA * 0.5f;
    const float dot_x = center - (count - 1) * DOT_SPACING * 0.5f;
    for (int i = 0; i < count; ++i) {
        dl->AddCircleFilled(ImVec2(dot_x + i * DOT_SPACING, dot_y), DOT_RADIUS, ImGui::GetColorU32(i == p_value ? ImGuiCol_Text : ImGuiCol_TextDisabled));
    }
    return next;
}

static int _draw_dropdown(const std::vector<std::string>& p_levels, int p_value, bool p_is_preset)
{
    int next = p_value;
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::BeginCombo("##value", p_levels[p_value].c_str())) {
        for (int i = 0; i < (int)p_levels.size(); ++i) {
            if (p_is_preset && i >= (int)settings_presets.size() && i != p_value) continue;
            if (ImGui::Selectable(p_levels[i].c_str(), i == p_value)) next = i;
        }
        ImGui::EndCombo();
    }
    return next;
}

static int _draw_slider(int p_value)
{
    int next = p_value;
    ImGui::SetNextItemWidth(std::max(1.0f, ImGui::GetContentRegionAvail().x - SLIDER_NUMBER_WIDTH));
    ImGui::SliderInt("##value", &next, SLIDER_MIN, SLIDER_MAX, "", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    ImGui::Text("%d", next);
    return next;
}

void SettingsMenu::load(const std::filesystem::path& p_path)
{
    path = p_path;
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && applied.load(path) != Error::OK) log_write("Settings: couldn't read '%s', using defaults.", path.string().c_str());
    pending = applied;
}

void SettingsMenu::show()
{
    pending = applied;
    open = true;
}

bool SettingsMenu::close()
{
    open = false;
    if (pending == applied) return false;
    applied = pending;
    if (applied.save(path) != Error::OK) log_write("Settings: couldn't save '%s'.", path.string().c_str());
    return true;
}

bool SettingsMenu::draw()
{
    if (!open) return false;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(620.0f, 420.0f), ImGuiCond_Appearing);
    bool keep_open = true;
    if (ImGui::Begin("Settings", &keep_open, ImGuiWindowFlags_NoCollapse)) {
        if (ImGui::BeginTabBar("##settings_tabs")) {
            for (const SettingsTab& tab : settings_tabs) {
                if (!ImGui::BeginTabItem(tab.label.c_str())) continue;
                if (ImGui::BeginTable("##rows", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
                    ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                    ImGui::TableSetupColumn("value", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                    for (const Setting& s : tab.settings) {
                        ImGui::PushID(s.label.c_str());
                        ImGui::BeginDisabled(s.locked());
                        ImGui::TableNextRow(0, ImGui::GetFrameHeight() + DOT_AREA);
                        ImGui::TableNextColumn();
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextUnformatted(s.label.c_str());
                        ImGui::TableNextColumn();
                        int current = pending.*s.value;
                        if (s.kind != SettingKind::SLIDER) current = std::clamp(current, 0, std::max(0, (int)s.levels.size() - 1));
                        int next = current;
                        if (s.kind == SettingKind::SLIDER) next = _draw_slider(current);
                        else if (!s.levels.empty() && s.kind == SettingKind::DROPDOWN) next = _draw_dropdown(s.levels, current, s.value == &UserSettings::preset);
                        else if (!s.levels.empty()) next = _draw_cycle(s.levels, current);
                        if (next != current) settings_set(pending, s.value, next);
                        ImGui::EndDisabled();
                        ImGui::PopID();
                    }
                    ImGui::EndTable();
                }
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
    }
    ImGui::End();
    return !keep_open;
}

}
