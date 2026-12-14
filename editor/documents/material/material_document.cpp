#include <editor/documents/material/material_document.h>
#include <core/base/error.h>
#include <core/rendering/renderer.h>
#include <editor/assets/builtin_meshes.h>
#include <editor/documents/material/panels/material_details_panel.h>
#include <algorithm>
#include <cmath>

namespace lumen {

Error MaterialDocument::create(EditorContext& ctx)
{
    using enum Error;
    if (!_resolve_path(ctx)) return FAILED;
    if (material.load(path) != OK || material.guid != guid) {
        log_write("Material: failed to load '%s'.", path.string().c_str());
        return FAILED;
    }
    saved = material;
    _refresh_title();

    _create_layout();
    viewport.allow_grid = false;
    layout.add_panel<MaterialDetailsPanel>()->tab = this;

    _create_preview();
    if (ctx.renderer && BuiltinMeshes::ensure_sphere()) {
        ctx.renderer->geometry.load(BuiltinMeshes::SPHERE, BuiltinMeshes::sphere_bin());
        ctx.renderer->mesh_slots.set(_preview_model, BuiltinMeshes::SPHERE, { material.guid });
    }

    orbit.update();
    return OK;
}

void MaterialDocument::destroy(EditorContext& ctx)
{
    if (ctx.renderer && dirty()) ctx.renderer->materials.set(saved);
    AssetDocument::destroy(ctx);
}

Error MaterialDocument::save(EditorContext& ctx)
{
    (void)ctx;
    if (material.save(path) != Error::OK) {
        log_write("Material: failed to save '%s'.", path.string().c_str());
        return Error::FAILED;
    }
    saved = material;
    return Error::OK;
}

void MaterialDocument::tick(EditorContext& ctx, float p_dt)
{
    (void)p_dt;
    _update_orbit();
    _frame_preview(ctx);
    orbit.update();
}

void MaterialDocument::fit(EditorContext& ctx, float p_aspect)
{
    if (!ctx.renderer || p_aspect <= 0.0f) return;
    const LMesh* mesh = ctx.renderer->geometry.get(ctx.renderer->geometry.find(BuiltinMeshes::SPHERE));
    if (!mesh) return;
    const float half_y = orbit.camera.fov_y * 0.5f;
    const float half_x = std::atan(std::tan(half_y) * p_aspect);
    const float radius = std::max(mesh->bounds_sphere.w / std::sqrt(3.0f), 0.001f);
    orbit.target = glm::vec3(mesh->bounds_sphere);
    orbit.distance = radius / std::sin(std::min(half_x, half_y)) * FIT_MARGIN;
    orbit.min_distance = orbit.distance;
    orbit.max_distance = orbit.distance;
    orbit.update();
    _framed = true;
}

void MaterialDocument::_frame_preview(EditorContext& ctx)
{
    if (_framed || !ctx.renderer) return;
    if (const LMesh* mesh = ctx.renderer->geometry.get(ctx.renderer->geometry.find(BuiltinMeshes::SPHERE))) {
        orbit.frame(glm::vec3(mesh->bounds_sphere), mesh->bounds_sphere.w);
        _framed = true;
    }
}

}
