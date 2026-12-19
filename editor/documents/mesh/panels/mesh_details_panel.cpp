#include <editor/documents/mesh/panels/mesh_details_panel.h>
#include <editor/documents/mesh/mesh_document.h>
#include <core/base/strings.h>
#include <editor/assets/asset_field.h>
#include <editor/ui/ui_widgets.h>
#include <editor/assets/import/import_dialog.h>
#include <editor/assets/import/mesh_cooker.h>
#include <editor/viewport/shape_gizmo.h>
#include <drivers/windows/dialogs_win32.h>
#include <editor/assets/import/asset_import_tracker.h>
#include <IconsFontAwesome6.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cstdio>
#include <vector>

namespace hh {

void MeshDetailsPanel::_draw_warnings(EditorContext& ctx)
{
    (void)ctx;
    const RigPreview& rig = tab->rig_preview;
    if (rig.skinned && rig.missing_joints) ui_warning("%u of %u joints aren't in this skeleton", rig.missing_joints, (uint32_t)rig.rig.joints.size());
    const uint32_t slots = tab->mesh_stats.slots;
    uint32_t empty = 0;
    for (uint32_t i = 0; i < slots; ++i) {
        if (i >= tab->materials.size() || !tab->materials[i].valid()) empty++;
    }
    if (empty) ui_warning("%u of %u material slots are empty", empty, slots);
    if (tab->materials.size() > slots && slots) ui_warning("Materials past slot %u aren't used by this mesh", slots - 1);
}

void MeshDetailsPanel::draw_contents(EditorContext& ctx)
{
    if (!tab) return;
    ui_field_push_style();

    if (ui_category("Info")) {
        const MeshStats& s = tab->mesh_stats;
        tab->draw_info();
        ImGui::Text("Vertices: %s", fmt_count(s.vertices));
        ImGui::Text("Triangles: %s", fmt_count(s.triangles));
        ImGui::Text("Material Slots: %u", s.slots);
        if (s.joints) ImGui::Text("Joints: %u", s.joints);
        ImGui::Text("Meshlets: %s", fmt_count(s.meshlets));
        ImGui::Text("Meshlet Vertices: %s", fmt_count(s.meshlet_vertices));
        ImGui::Text("Meshlet Triangles: %s", fmt_count(s.meshlet_triangles));
        ImGui::Text("LODs: %u", s.lods);
        ImGui::Text("Size: %.2fm x %.2fm x %.2fm", s.size.x, s.size.y, s.size.z);
    }

    if (ui_category("Collision")) {
        ImGui::TextDisabled("Triangle collision is generated on import (%s).", tab->mesh_stats.joints ? "none for skinned meshes" : "simplified render mesh");
        ImGui::TextDisabled("Reimport the source to change the mesh, its LODs, proxy or collision.");
    }

    char materials_header[48];
    std::vector<Guid>& mats = tab->materials;
    const uint32_t material_count = std::max<uint32_t>(tab->mesh_stats.slots, (uint32_t)mats.size());
    std::snprintf(materials_header, sizeof(materials_header), "Materials (%u)###materials", material_count);
    if (ui_category(materials_header)) {
        const bool locked = tab->locked(ctx);
        if (locked) ImGui::BeginDisabled();
        if (material_count == 0) ImGui::TextDisabled("No material slots");
        bool changed = false;
        for (uint32_t i = 0; i < material_count; ++i) {
            char id[32];
            std::snprintf(id, sizeof(id), "###mesh_material_%u", i);
            char slot[32];
            std::snprintf(slot, sizeof(slot), i < tab->mesh_stats.slots ? "Slot %u" : "Slot %u (unused)", i);
            Guid m = i < mats.size() ? mats[i] : Guid{};
            if (asset_field(ctx, slot, id, m, AssetType::MATERIAL)) {
                if (i >= mats.size()) mats.resize(i + 1);
                mats[i] = m;
                changed = true;
            }
        }
        while (changed && !mats.empty() && !mats.back().valid()) mats.pop_back();
        if (tab->materials_dirty()) ImGui::TextDisabled("Save (Ctrl+S) to apply the materials to the scene.");
        if (locked) ImGui::EndDisabled();
    }

    ui_category_flush();
    _draw_warnings(ctx);
    ui_field_pop_style();
}

}
