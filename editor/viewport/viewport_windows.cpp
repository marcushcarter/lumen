#include <editor/viewport/viewport_windows.h>
#include <editor/application/editor_context.h>
#include <core/settings/settings_ui.h>
#include <imgui.h>

namespace lumen {

static constexpr ImVec2 WINDOW_SIZE = ImVec2(520.0f, 420.0f);

UserSettings& editor_game_settings()
{
    static UserSettings settings;
    return settings;
}

static void _draw_game_settings(EditorContext& ctx)
{
    const bool live = ctx.pie_is_playing && ctx.pie_is_playing();
    if (!live) ImGui::TextDisabled("Applies while Simulating or Playing.");
    settings_draw(editor_game_settings(), true);
}

static ViewportWindow windows[] = {
    { "Game Settings", _draw_game_settings },
};

void viewport_windows_menu()
{
    for (ViewportWindow& w : windows) {
        if (ImGui::MenuItem(w.name, nullptr, w.open)) w.open = !w.open;
    }
}

void viewport_windows_draw(EditorContext& ctx)
{
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    for (ViewportWindow& w : windows) {
        if (!w.open) continue;
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(WINDOW_SIZE, ImGuiCond_FirstUseEver);
        if (ImGui::Begin(w.name, &w.open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) w.draw(ctx);
        ImGui::End();
    }
}

}
