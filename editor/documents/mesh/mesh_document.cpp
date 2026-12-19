#include <editor/documents/mesh/mesh_document.h>
#include <core/rendering/debug_draw.h>
#include <core/assets/asset_common.h>
#include <core/io/file_io.h>
#include <core/project/project.h>
#include <core/rendering/renderer.h>
#include <core/scene/components.h>
#include <core/scene/scene.h>
#include <editor/documents/mesh/panels/mesh_details_panel.h>
#include <editor/viewport/viewport.h>
#include <editor/assets/import/mesh_cooker.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <toml++/toml.hpp>
#include <algorithm>
#include <sstream>

namespace hh {

Error MeshDocument::create(EditorContext& ctx)
{
    using enum Error;
    if (!_resolve_path(ctx)) return FAILED;
    _refresh_title();

    _create_layout();
    layout.add_panel<MeshDetailsPanel>()->tab = this;

    _create_preview();
    if (MeshInstanceComponent* m = preview.try_get<MeshInstanceComponent>(_preview_entity)) m->is_static = false;
    preview.static_version++;
    preview.add<PoseComponent>(_preview_entity);
    Guid asset_guid;
    mesh_asset_materials(path, asset_guid, saved_materials);
    materials = saved_materials;
    _preview_materials = materials;
    ctx.renderer->mesh_slots.set(_preview_model, guid, _preview_materials);

    orbit.update();
    return OK;
}

Error MeshDocument::save(EditorContext& ctx)
{
    using enum Error;
    if (!dirty() || !ctx.project) return OK;
    if (materials_dirty()) {
        if (!mesh_save_asset_materials(path, materials)) {
            log_write("Mesh: failed to save the materials of '%s'.", path.string().c_str());
            return FAILED;
        }
        saved_materials = materials;
        if (ctx.renderer) ctx.renderer->mesh_slots.set(guid, guid, materials);
    }
    _refresh_title();
    return OK;
}

void MeshDocument::tick(EditorContext& ctx, float)
{
    _update_orbit();
    _refresh_stats(ctx);
    if (ImGui::GetTime() - _materials_poll >= STATS_POLL_S) {
        _materials_poll = ImGui::GetTime();
        _refresh_materials(ctx);
    }
    if (ctx.renderer && materials != _preview_materials) {
        _preview_materials = materials;
        ctx.renderer->mesh_slots.set(_preview_model, guid, _preview_materials);
    }
    rig_preview.refresh(ctx, guid);
    if (rig_preview.version != _applied_version) {
        rig_preview.apply(preview, _preview_entity);
        _applied_version = rig_preview.version;
    }
    _frame(ctx);
    orbit.update();
}

void MeshDocument::_frame(EditorContext& ctx)
{
    if ((_framed && _framed_version == rig_preview.version) || !ctx.renderer) return;
    vec3 center;
    float radius;
    if (!rig_preview.bounds(ctx.renderer->geometry, guid, center, radius)) return;
    orbit.frame(center, radius);
    _framed = true;
    _framed_version = rig_preview.version;
}

void MeshDocument::_refresh_stats(EditorContext& ctx)
{
    const double now = ImGui::GetTime();
    if (now - _stats_poll < STATS_POLL_S || !ctx.project) return;
    _stats_poll = now;

    const std::filesystem::path bin = ctx.project->content_path(guid);
    std::error_code ec;
    const std::filesystem::file_time_type t = std::filesystem::last_write_time(bin, ec);
    if (ec || t == _stats_time) return;
    _stats_time = t;
    _framed = false;
    if (!mesh_read_stats(bin, mesh_stats)) mesh_stats = {};
}

void MeshDocument::_refresh_materials(EditorContext& ctx)
{
    (void)ctx;
    if (path.empty()) return;
    Guid asset_guid;
    std::vector<Guid> disk;
    if (!mesh_asset_materials(path, asset_guid, disk) || disk == saved_materials) return;
    if (!materials_dirty()) materials = disk;
    saved_materials = disk;
}


}
