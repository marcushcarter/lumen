#include <game/application/settings_menu.h>
#include <core/settings/settings_ui.h>
#include <core/base/error.h>
#include <imgui.h>

namespace lumen {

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
    if (ImGui::Begin("Settings", &keep_open, ImGuiWindowFlags_NoCollapse)) settings_draw(pending, false);
    ImGui::End();
    return !keep_open;
}

}
