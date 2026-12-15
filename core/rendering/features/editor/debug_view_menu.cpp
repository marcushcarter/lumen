#include <core/rendering/features/editor/debug_view_menu.h>
#include <core/rendering/features/editor/debug_view.h>
#include <imgui.h>

namespace lumen {

void debug_view_menu_items(int& r_view)
{
    int i = 0;
    while (i < DEBUG_VIEW_COUNT) {
        const DebugView& d = DEBUG_VIEWS[i];
        if (!d.category) {
            if (ImGui::MenuItem(d.name, nullptr, i == r_view)) r_view = i;
            i++;
            continue;
        }
        const DebugViewCategory* root = d.category->root();
        int j = i;
        bool any = false;
        while (j < DEBUG_VIEW_COUNT && DEBUG_VIEWS[j].category && DEBUG_VIEWS[j].category->root() == root) {
            if (DEBUG_VIEWS[j].name && !DEBUG_VIEWS[j].hidden) any = true;
            j++;
        }
        if (any && ImGui::BeginMenu(root->name)) {
            const DebugViewCategory* group = nullptr;
            for (int k = i; k < j; k++) {
                if (!DEBUG_VIEWS[k].name || DEBUG_VIEWS[k].hidden) continue;
                if (DEBUG_VIEWS[k].category != group) {
                    group = DEBUG_VIEWS[k].category;
                    if (group->parent) ImGui::SeparatorText(group->name);
                }
                if (ImGui::MenuItem(DEBUG_VIEWS[k].name, nullptr, k == r_view)) r_view = k;
            }
            ImGui::EndMenu();
        }
        i = j;
    }
}

}
