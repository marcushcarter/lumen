#include <editor/export/build_panel.h>
#include <core/base/error.h>
#include <core/project/project.h>
#include <editor/export/project_exporter.h>
#include <editor/ui/ui_widgets.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <cfloat>
#include <cstdio>

namespace lumen {

bool BuildPanel::_text_setting(const char* p_label, const char* p_hint, const char* p_tooltip, char* r_buf, std::string& r_value)
{
    if (ImGui::GetActiveID() != ImGui::GetID(p_label) && r_value != r_buf) std::snprintf(r_buf, MAX_TEXT, "%s", r_value.c_str());
    ImGui::InputTextWithHint(p_label, p_hint, r_buf, MAX_TEXT);
    const bool changed = ImGui::IsItemDeactivatedAfterEdit();
    if (changed) r_value = r_buf;
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", p_tooltip);
    return changed;
}

void BuildPanel::draw_contents(EditorContext& ctx)
{
    if (!ctx.project || !ctx.project->loaded()) {
        ImGui::TextDisabled("No project loaded.");
        return;
    }
    Project& project = *ctx.project;
    ui_field_push_style();

    ImGui::Text("Project: %s", project.name.c_str());
    ui_spacing();

    const std::string default_name = project.default_export_name();
    const std::string default_exe = default_name + ".exe";
    bool changed = false;
    changed |= _text_setting("Folder##build", default_name.c_str(), "Name of the folder the build is written to", folder_buf, project.settings.export_folder);
    changed |= _text_setting("Executable##build", default_exe.c_str(), "Name of the built game executable", exe_buf, project.settings.export_exe);
    if (changed && project.save() != Error::OK) log_write("Build: failed to save '%s'.", project.root.string().c_str());

    ui_spacing();
    if (ImGui::Button(ICON_FA_HAMMER "  Build...", ImVec2(-FLT_MIN, 0.0f))) ProjectExporter::run_with_dialog(project);

    ui_field_pop_style();
}

}
