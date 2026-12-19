#pragma once
#include <core/assets/mesh.h>
#include <editor/assets/import/mesh_cooker.h>
#include <editor/assets/rig_preview.h>
#include <editor/documents/asset_document.h>
#include <editor/ui/ui_style.h>
#include <IconsFontAwesome6.h>
#include <filesystem>
#include <vector>

namespace hh {

struct MeshDocument : AssetDocument
{
    static constexpr DocumentKind KIND = DocumentKind::MESH;
    static constexpr const char* ICON = ICON_FA_CUBE;
    static constexpr double STATS_POLL_S = 1.0;

    MeshStats mesh_stats;
    RigPreview rig_preview;

    std::vector<Guid> materials;
    std::vector<Guid> saved_materials;
    std::vector<Guid> _preview_materials;

    std::filesystem::file_time_type _stats_time{};
    double _stats_poll = -1.0e9;
    double _materials_poll = -1.0e9;
    bool _framed = false;
    uint64_t _framed_version = 0;
    uint64_t _applied_version = 0;

    const char* _type_name() const override { return "Mesh"; }
    void _refresh_stats(EditorContext& ctx);
    void _refresh_materials(EditorContext& ctx);

    void _frame(EditorContext& ctx);

    bool materials_dirty() const { return materials != saved_materials; }
    // The mesh itself is fixed at import; only its material slots are edited here.
    bool dirty() const override { return materials_dirty(); }
    Error create(EditorContext& ctx) override;
    Error save(EditorContext& ctx) override;
    void tick(EditorContext& ctx, float p_dt) override;
};

}
