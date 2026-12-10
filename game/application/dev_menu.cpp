#include <game/application/dev_menu.h>
#include <core/application/frame_stats.h>
#include <core/rendering/features/editor/debug_view.h>
#include <core/rendering/features/editor/debug_view_menu.h>
#include <core/settings/settings_ui.h>
#include <core/base/error.h>
#include <imgui.h>
#include <algorithm>

namespace lumen {

void DevMenu::load(const std::filesystem::path& p_path)
{
    path = p_path;
    std::error_code ec;
    if (std::filesystem::exists(path, ec) && applied.load(path) != Error::OK) log_write("Settings: couldn't read '%s', using defaults.", path.string().c_str());
    saved = applied;
}

void DevMenu::show()
{
    open = true;
}

void DevMenu::close()
{
    open = false;
    if (applied == saved) return;
    saved = applied;
    if (applied.save(path) != Error::OK) log_write("Settings: couldn't save '%s'.", path.string().c_str());
}

bool DevMenu::draw(const FrameStats& p_stats)
{
    if (!open) return false;

    ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSize(ImVec2(620.0f, 560.0f), ImGuiCond_Appearing);
    bool keep_open = true;
    if (ImGui::Begin("Dev Tools", &keep_open, ImGuiWindowFlags_NoCollapse)) {
        if (ImGui::CollapsingHeader("Stats", ImGuiTreeNodeFlags_DefaultOpen)) {
            const float fps = p_stats.frame_avg > 0.0f ? 1000.0f / p_stats.frame_avg : 0.0f;
            ImGui::Text("Frame %.2f ms (%.0f fps), peak %.2f ms", p_stats.frame_avg, fps, p_stats.frame_peak);
            ImGui::Text("GPU %.2f ms, wait %.2f ms", p_stats.gpu_avg, p_stats.wait_avg);
            const int count = (int)p_stats.sample_count;
            const int offset = count < (int)FrameStats::HISTORY ? 0 : (int)p_stats.sample_head;
            ImGui::PlotLines("##frame_ms", p_stats.frame_samples, count, offset, nullptr, 0.0f, std::max(p_stats.frame_peak, 1.0f), ImVec2(-FLT_MIN, 60.0f));
        }
        if (ImGui::CollapsingHeader("View", ImGuiTreeNodeFlags_DefaultOpen)) {
            debug_view = std::clamp(debug_view, 0, DEBUG_VIEW_COUNT - 1);
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##debug_view", DEBUG_VIEWS[debug_view].name)) {
                debug_view_menu_items(debug_view);
                ImGui::EndCombo();
            }
        }
        if (ImGui::CollapsingHeader("Settings", ImGuiTreeNodeFlags_DefaultOpen)) settings_draw(applied, false);
    }
    ImGui::End();
    return !keep_open;
}

}
