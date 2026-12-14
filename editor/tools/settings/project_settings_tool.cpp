#include <editor/tools/settings/project_settings_tool.h>
#include <editor/assets/asset_field.h>
#include <editor/assets/import/icon_cooker.h>
#include <editor/assets/import/splash_cooker.h>
#include <editor/ui/toolbar_row.h>
#include <editor/ui/ui_widgets.h>
#include <core/project/project.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <cfloat>
#include <cstdio>

namespace lumen {

Error ProjectSettingsTool::create(EditorContext& ctx)
{
    using enum Error;
    if (!ctx.project || !ctx.project->loaded()) return FAILED;
    saved = ctx.project->settings;
    edit = saved;
    _title = "Project Settings";
    layout.add("Game", [this](EditorContext& r_ctx) { _draw_game(r_ctx); });
    layout.add("Window", [this](EditorContext& r_ctx) { _draw_window(r_ctx); });
    return OK;
}

Error ProjectSettingsTool::save(EditorContext& ctx)
{
    using enum Error;
    Project& project = *ctx.project;
    const bool icon_changed = edit.window_icon != project.settings.window_icon;
    const bool splash_changed = edit.splash_image != project.settings.splash_image;
    edit.export_folder = project.settings.export_folder;
    edit.export_exe = project.settings.export_exe;
    project.settings = edit;
    if (project.save() != OK) {
        log_write("Project Settings: failed to save '%s'.", project.root.string().c_str());
        return FAILED;
    }
    saved = edit;
    if (icon_changed && IconCooker::cook_icon(project) != OK) log_write("Project Settings: the window icon couldn't be cooked.");
    if (splash_changed && SplashCooker::cook_splash(project) != OK) log_write("Project Settings: the splash image couldn't be cooked.");
    return OK;
}

void ProjectSettingsTool::on_update(EditorContext& ctx, float p_dt)
{
    (void)p_dt;
    layout.draw(ctx, [this](EditorContext& r_ctx) {
        ToolbarRow bar;
        bar.begin();
        bar.save(r_ctx, *this);
        bar.end();
    });
}

bool ProjectSettingsTool::_text_setting(const char* p_label, const char* p_hint, const char* p_tooltip, char* r_buf, std::string& r_value)
{
    if (ImGui::GetActiveID() != ImGui::GetID(p_label) && r_value != r_buf) std::snprintf(r_buf, MAX_TEXT, "%s", r_value.c_str());
    ImGui::InputTextWithHint(p_label, p_hint, r_buf, MAX_TEXT);
    const bool changed = ImGui::IsItemDeactivatedAfterEdit();
    if (changed) r_value = r_buf;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", p_tooltip);
    return changed;
}

void ProjectSettingsTool::_draw_game(EditorContext& ctx)
{
    asset_field(ctx, "Start Scene", "###start_scene", edit.start_scene, AssetType::SCENE);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("The scene the game opens when you Run it or play an export");
    if (!edit.start_scene.valid()) ui_warning("No start scene: Run and exports open an empty scene");
}

void ProjectSettingsTool::_draw_window(EditorContext& ctx)
{
    const Project& project = *ctx.project;
    _text_setting("Title", project.name.c_str(), "Leave empty to use the project name", title_buf, edit.window_title);
    ImGui::DragInt("Width##v", &edit.width, 1.0f, 1, 16384, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (ImGui::Button("Reset##w")) edit.width = ProjectSettings::DEFAULT_WIDTH;
    ImGui::DragInt("Height##v", &edit.height, 1.0f, 1, 16384, "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine();
    if (ImGui::Button("Reset##h")) edit.height = ProjectSettings::DEFAULT_HEIGHT;
    asset_field(ctx, "Icon", "###window_icon", edit.window_icon, AssetType::TEXTURE);
    asset_field(ctx, "Splash Image", "###splash_image", edit.splash_image, AssetType::TEXTURE);
}

}
