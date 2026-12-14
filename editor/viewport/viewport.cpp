#include <editor/viewport/viewport.h>
#include <editor/viewport/viewport_windows.h>
#include <drivers/imgui/imgui_driver.h>
#include <editor/ui/toolbar_row.h>
#include <editor/ui/ui_widgets.h>
#include <editor/ui/ui_style.h>
#include <editor/layout/panel.h>
#include <core/application/frame_stats.h>
#include <core/rendering/renderer.h>
#include <core/base/profiling.h>
#include <core/rendering/render_graph.h>
#include <core/rendering/render_path/editor_render_path.h>
#include <core/rendering/features/editor/debug_view.h>
#include <core/rendering/features/editor/debug_view_menu.h>
#include <core/scene/scene.h>
#include <core/scene/components.h>
#include <core/scene/template.h>
#include <editor/assets/asset_drag_payload.h>
#include <editor/documents/scene/editor_selection.h>
#include <editor/documents/scene/editor_spawn.h>
#include <editor/documents/scene/template_document.h>
#include <editor/play/editor_play.h>
#include <core/rendering/debug_draw.h>
#include <core/animation/bone_debug.h>
#include <IconsFontAwesome6.h>
#include <imgui_internal.h>
#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <cmath>
#include <iterator>

namespace lumen {

static constexpr const char* VIEW_OVERLAY_NAMES[] = { "None", "Collision", "Bones", "Debug Lines", "Buoyancy", "Water Flow" };
static_assert(std::size(VIEW_OVERLAY_NAMES) == (size_t)ViewOverlay::COUNT);
static constexpr uint32_t EDITOR_LINE_MASK = (uint32_t)DebugCategory::GENERAL | (uint32_t)DebugCategory::COLLISION | (uint32_t)DebugCategory::BONES;

ViewportView& viewport_view()
{
    static ViewportView view;
    return view;
}

static void _outline_rect(EditorContext& ctx, OutlineFeature& r_outline, const Scene& p_world, const std::vector<Entity>& p_entities)
{
    static constexpr size_t MAX_BOUNDED = 4096;
    const Scene& world = p_world;
    const Renderer& renderer = *ctx.renderer;
    if (p_entities.size() > MAX_BOUNDED || renderer.main_view.output_width == 0 || renderer.main_view.output_height == 0) {
        r_outline.set_rect(vec2(0.0f), vec2(1.0f));
        return;
    }
    const Camera& cam = renderer.main_view.camera;
    const mat4 view_proj = cam.view_proj((float)renderer.main_view.output_width / (float)renderer.main_view.output_height);
    vec2 lo(FLT_MAX);
    vec2 hi(-FLT_MAX);
    bool full = false;

    auto add_box = [&](const mat4& p_mvp, vec3 p_min, vec3 p_max) {
        vec2 box_lo(FLT_MAX);
        vec2 box_hi(-FLT_MAX);
        uint32_t behind = 0;
        for (uint32_t c = 0; c < 8; c++) {
            const vec3 corner((c & 1) ? p_max.x : p_min.x, (c & 2) ? p_max.y : p_min.y, (c & 4) ? p_max.z : p_min.z);
            const vec4 clip = p_mvp * vec4(corner, 1.0f);
            if (clip.w <= cam.near_z) {
                behind++;
                continue;
            }
            const vec2 uv = vec2(clip) / clip.w * 0.5f + 0.5f;
            box_lo = min(box_lo, uv);
            box_hi = max(box_hi, uv);
        }
        if (behind == 8) return;
        if (behind > 0) {
            full = true;
            return;
        }
        lo = min(lo, box_lo);
        hi = max(hi, box_hi);
    };

    for (const Entity e : p_entities) {
        const TransformComponent* xf = world.try_get<TransformComponent>(e);
        if (!xf || world.has<DisabledTag>(e)) continue;
        const mat4 mvp = view_proj * world.world_matrix(e);
        if (const MeshComponent* m = world.try_get<MeshComponent>(e)) {
            const uint32_t mesh_index = renderer.mesh_slots.mesh_index(m->mesh);
            const PoseComponent* pose = world.has<StaticTag>(e) ? nullptr : world.try_get<PoseComponent>(e);
            vec3 box_min, box_max;
            renderer.geometry.posed_box(mesh_index, pose ? pose->skin.data() : nullptr, pose ? (uint32_t)pose->skin.size() : 0u, box_min, box_max);
            if (renderer.geometry.get(mesh_index)) add_box(mvp, box_min, box_max);
        }
        if (full) break;
    }
    if (full) r_outline.set_rect(vec2(0.0f), vec2(1.0f));
    else r_outline.set_rect(lo, hi);
}

static constexpr float BUOYANCY_DEBUG_RADIUS = 128.0f;
static constexpr uint32_t WATER_SPRING_COLOR = debug_rgb(0x33FFFF);
static constexpr uint32_t WATER_LEVEL_COLOR = debug_rgb(0x1A40FF);
static constexpr float WATER_ARROW_MIN = 1.5f;
static constexpr float WATER_ARROW_WIDTH = 4.0f;
static constexpr uint32_t WATER_LEVEL_HATCH = 8;

static void _draw_water_sources(DebugDraw& r_draw, const Scene& p_world)
{
    p_world.view<WaterSourceComponent>(Exclude<DisabledTag>{}, [&](Entity p_entity, const WaterSourceComponent& p_water) {
        if (!p_world.has<TransformComponent>(p_entity)) return;
        const mat4 xf = p_world.world_matrix(p_entity);
        const vec3 he = p_water.half_extents;
        const auto at = [&](const vec3& p_local) { return vec3(xf * vec4(p_local, 1.0f)); };
        if (p_water.type == WaterSourceType::LEVEL) {
            r_draw.box(xf, he, { .color = WATER_LEVEL_COLOR });
            const DebugDraw::Style top{ .color = WATER_LEVEL_COLOR, .width = 2.0f };
            for (uint32_t i = 0; i <= WATER_LEVEL_HATCH; i++) {
                const float t = (float)i / (float)WATER_LEVEL_HATCH * 2.0f - 1.0f;
                r_draw.line(at(vec3(-he.x, he.y, t * he.z)), at(vec3(he.x, he.y, t * he.z)), top);
                r_draw.line(at(vec3(t * he.x, he.y, -he.z)), at(vec3(t * he.x, he.y, he.z)), top);
            }
            return;
        }
        r_draw.box(xf, he, { .color = WATER_SPRING_COLOR });
        const vec3 base = at(vec3(0.0f));
        const vec3 top = at(vec3(0.0f, he.y, 0.0f));
        const float size = std::max(WATER_ARROW_MIN, length(at(vec3(he.x, 0.0f, he.z)) - base));
        r_draw.arrow(base, vec3(base.x, std::max(top.y, base.y) + size, base.z), { .color = WATER_SPRING_COLOR, .width = WATER_ARROW_WIDTH });
    });
}

bool Viewport::_draw_gizmo(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size, bool p_hover_ok)
{
    if (!ctx.scene || !ctx.selection || p_size.x < 2.0f || p_size.y < 2.0f) {
        gizmo.reset();
        return false;
    }
    const Entity selected = ctx.selection->primary();
    if (!ctx.scene->has<TransformComponent>(selected)) {
        gizmo.reset();
        shape_gizmo.reset();
        return false;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const TransformGizmo::Frame frame = ShapeGizmo::frame(ctx.renderer->main_view.camera, p_pos, p_size);
    const bool input_ok = ImGui::IsMousePosValid() && !io.AppFocusLost && !io.WantTextInput;

    CollisionComponent* collision = ctx.scene->try_get<CollisionComponent>(selected);
    const int32_t shape = ctx.selection->shape();
    if (collision && collision->source == CollisionSource::SHAPES && shape >= 0 && shape < (int32_t)std::min(collision->shape_count, COLLISION_MAX_SHAPES)) {
        gizmo.reset();
        CollisionShapeEntry& s = collision->shapes[shape];
        const ShapeEdit edit{ .kind = s.type, .position = &s.position, .rotation = &s.rotation, .half_extents = &s.half_extents, .radius = &s.radius, .half_height = &s.half_height, .top_radius = &s.top_radius };
        bool shape_changed = false;
        const bool shape_hot = shape_gizmo.update(frame, ctx.scene->world_matrix(selected), gizmo_world, p_hover_ok && input_ok, edit, shape_changed);
        if (shape_changed) ctx.scene->touch(selected);
        return shape_hot;
    }
    shape_gizmo.reset();
    TransformComponent xf = ctx.scene->world_transform(selected);
    bool changed = false;
    const bool hot = gizmo.update(frame, gizmo_world, p_hover_ok && input_ok, xf, changed);
    if (changed) ctx.scene->set_world_matrix(selected, transform_matrix(xf));
    return hot;
}

const char* view_overlay_name(ViewOverlay p_overlay)
{
    return VIEW_OVERLAY_NAMES[std::min((size_t)p_overlay, std::size(VIEW_OVERLAY_NAMES) - 1)];
}

uint32_t view_overlay_kinds(ViewOverlay p_overlay)
{
    switch (p_overlay) {
        case ViewOverlay::COLLISION: return ENTITY_DEBUG_COLLISION;
        case ViewOverlay::BONES: return ENTITY_DEBUG_BONES;
        default: return 0;
    }
}

bool view_overlay_lines(ViewOverlay p_overlay)
{
    return p_overlay == ViewOverlay::DEBUG_LINES;
}

void Viewport::_submit_debug_draw(EditorContext& ctx, bool p_live)
{
    const ViewportView& view = viewport_view();
    if (view.culling_paused) _draw_cull_frustum(ctx);
    if (p_live && view.overlay == ViewOverlay::BUOYANCY) play->physics_system.physics.debug_draw_buoyancy(debug_draw(), play->physics_system.focus, BUOYANCY_DEBUG_RADIUS);
    if (!ctx.renderer) return;
    const Scene* scene = p_live ? &play->runtime : ctx.scene;
    if (!scene) return;
    if (view.overlay == ViewOverlay::WATER_FLOW) {
        _draw_water_sources(debug_draw(), *scene);
        if (p_live) play->physics_system.water.debug_draw_flow(debug_draw(), ctx.renderer->main_view.camera.position);
    }

    const EntityDebugSource source{ .renderer = *ctx.renderer, .project = ctx.project, .meshes = &collision_meshes };
    debug_draw_nearby(debug_draw(), *scene, source, view_overlay_kinds(view.overlay), ctx.renderer->main_view.camera);
}

void Viewport::_draw_cull_frustum(EditorContext& ctx)
{
    if (!ctx.render_path || !ctx.render_path->geometry.frozen) return;
    const CameraUniform& cam = ctx.render_path->geometry.frozen_camera;
    const vec3 eye = vec3(cam.position);
    const float t = CULL_FRUSTUM_DISTANCE / cam.far_z;
    vec3 near_pts[4];
    vec3 far_pts[4];
    static constexpr vec2 CORNERS[4] = { vec2(-1.0f, -1.0f), vec2(1.0f, -1.0f), vec2(1.0f, 1.0f), vec2(-1.0f, 1.0f) };
    for (uint32_t i = 0; i < 4; i++) {
        const vec4 n = cam.inv_view_proj * vec4(CORNERS[i], 1.0f, 1.0f);
        const vec4 f = cam.inv_view_proj * vec4(CORNERS[i], 0.0f, 1.0f);
        near_pts[i] = vec3(n) / n.w;
        far_pts[i] = eye + (vec3(f) / f.w - eye) * t;
    }
    DebugDraw& draw = debug_draw();
    const DebugDraw::Style style{ .color = DebugDraw::YELLOW };
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t j = (i + 1) % 4;
        draw.line(near_pts[i], near_pts[j], style);
        draw.line(far_pts[i], far_pts[j], style);
        draw.line(eye, far_pts[i], style);
    }
    draw.point(eye, 4.0f, style);
}

struct ViewBar
{
    float x = 0.0f;
    float y = 0.0f;
    float h = 0.0f;

    bool combo(const char* p_id, const char* p_preview, float p_width)
    {
        const UiStyle& ui = ui_style();
        const ImVec2 a(x, y);
        const ImVec2 b(x + p_width, y + h);
        x = b.x + 1.0f;
        ImGui::SetCursorScreenPos(a);
        const ImGuiID popup = ImGui::GetID(p_id);
        const bool open_now = ImGui::IsPopupOpen(popup, ImGuiPopupFlags_None);
        if (ImGui::InvisibleButton(p_id, ImVec2(p_width, h), ImGuiButtonFlags_PressedOnClick) && !open_now) ImGui::OpenPopupEx(popup);
        const bool hovered = ImGui::IsItemHovered();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(a, b, (hovered || open_now) ? ui.color.field_hover : ui.color.field, ui.radius.sm);
        const float pad = ui.space.sm;
        const float arrow = ImFloor(ImGui::GetFontSize() * 0.32f);
        const ImVec2 ts = ImGui::CalcTextSize(p_preview);
        const ImVec2 tmin(a.x + pad, ImFloor(a.y + (h - ts.y) * 0.5f));
        const ImVec2 tmax(b.x - pad - arrow * 3.0f, b.y);
        ImGui::PushStyleColor(ImGuiCol_Text, ui.color.text);
        ImGui::RenderTextEllipsis(dl, tmin, tmax, tmax.x, p_preview, nullptr, &ts);
        ImGui::PopStyleColor();
        ui_chevron(dl, ImVec2(ImFloor(b.x - pad - arrow) + 0.5f, ImFloor(a.y + h * 0.5f) + 0.5f), arrow * 2.0f, ImGuiDir_Down, ui.color.text, ui.stroke.thin);
        ImGui::SetNextWindowPos(ImVec2(a.x, b.y), ImGuiCond_Always);
        ImGui::SetNextWindowSizeConstraints(ImVec2(p_width, 0.0f), ImVec2(FLT_MAX, FLT_MAX));
        ui_dropdown_push_style();
        const bool open = ImGui::BeginPopupEx(popup, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        if (!open) ui_dropdown_pop_style();
        return open;
    }

    void end_combo()
    {
        ImGui::EndPopup();
        ui_dropdown_pop_style();
    }

    bool toggle(const char* p_id, const char* p_label, const char* p_tip, bool p_on)
    {
        const UiStyle& ui = ui_style();
        const float w = ImMax(h, ImGui::CalcTextSize(p_label).x + ui.space.sm * 2.0f);
        const ImVec2 a(x, y);
        const ImVec2 b(x + w, y + h);
        x = b.x + 1.0f;
        ImGui::SetCursorScreenPos(a);
        const bool pressed = ImGui::InvisibleButton(p_id, ImVec2(w, h));
        const bool hovered = ImGui::IsItemHovered();
        if (p_tip && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", p_tip);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        if (p_on) dl->AddRectFilled(a, b, ui.color.accent, ui.radius.sm);
        else if (hovered) {
            dl->AddRectFilled(a, b, ui.color.tool_hover, ui.radius.sm);
            dl->AddRect(a, b, ui.color.accent, ui.radius.sm);
        }
        ui_text_centered(dl, a, b, p_on ? ui.color.active_icon : ui.color.text, p_label);
        return pressed;
    }
};

void Viewport::draw_bar(ImVec2 p_min, ImVec2 p_max, bool p_overlay)
{
    ViewportView& view = viewport_view();
    ImGui::SetCursorScreenPos(p_min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::BeginChild("##viewport_bar", ImVec2(p_max.x - p_min.x, p_max.y - p_min.y), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoBackground);
    ImGui::PopStyleVar();

    ViewBar bar;
    bar.h = p_max.y - p_min.y;
    bar.x = p_min.x;
    bar.y = p_min.y;
    const float combo_w = ImFloor(ImGui::GetFontSize() * 7.0f);

    const int selected_view = std::clamp(view.debug_view, 0, DEBUG_VIEW_COUNT - 1);
    if (bar.combo("##render_view", DEBUG_VIEWS[selected_view].name, combo_w * 1.4f)) {
        view.debug_view = selected_view;
        debug_view_menu_items(view.debug_view);
        bar.end_combo();
    }
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Render buffer");

    char overlay_label[64];
    std::snprintf(overlay_label, sizeof(overlay_label), "Overlay: %s", view_overlay_name(view.overlay));
    if (p_overlay && bar.combo("##overlay", overlay_label, combo_w * 1.8f)) {
        for (int i = 0; i < (int)ViewOverlay::COUNT; i++) {
            if (ImGui::MenuItem(VIEW_OVERLAY_NAMES[i], nullptr, (int)view.overlay == i)) view.overlay = (ViewOverlay)i;
        }
        bar.end_combo();
    }
    if (p_overlay && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("Debug drawn for everything nearby in view.");

    if (p_overlay) {
        static constexpr const char* SIM_TOOL_NAMES[] = { "Select", "Shape Spawn", "Physics Debugging" };
        static_assert(std::size(SIM_TOOL_NAMES) == (size_t)SimTool::COUNT);
        if (bar.combo("##sim_tool", SIM_TOOL_NAMES[(int)view.sim_tool], combo_w * 1.4f)) {
            for (int i = 0; i < (int)SimTool::COUNT; i++) {
                if (ImGui::MenuItem(SIM_TOOL_NAMES[i], nullptr, (int)view.sim_tool == i)) view.sim_tool = (SimTool)i;
            }
            bar.end_combo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("What left click does while simulating (game running, not in the player)");
        if (view.sim_tool == SimTool::SPAWN && bar.combo("##spawn_shape", spawn_shape_name(view.spawn_shape), combo_w)) {
            for (int i = 0; i < (int)SpawnShape::COUNT; i++) {
                if (ImGui::MenuItem(spawn_shape_name((SpawnShape)i), nullptr, (int)view.spawn_shape == i)) view.spawn_shape = (SpawnShape)i;
            }
            bar.end_combo();
        }
    }

    if (bar.toggle("##freeze_culling", ICON_FA_SNOWFLAKE "  Freeze Culling", view.culling_paused ? "Culling is frozen where you paused it" : "Freeze culling", view.culling_paused)) view.culling_paused = !view.culling_paused;
    if (bar.toggle("##wireframe", ICON_FA_CUBE "  Wireframe", "Draw geometry as wireframe", view.wireframe)) view.wireframe = !view.wireframe;
    if (bar.toggle("##stats", "IM", "Frame stats", view.stats)) view.stats = !view.stats;
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    ImGui::EndChild();
}

void Viewport::draw_stats(EditorContext& ctx, ImVec2 p_pos)
{
    const UiStyle& ui = ui_style();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const RenderView& v = ctx.renderer->main_view;
    const float ms = ctx.frame_stats ? ctx.frame_stats->frame_avg : 0.0f;
    const TerrainCache& terrain = ctx.renderer->terrain;
    const uint32_t patches = terrain.owner == &v.frame && terrain.frame_active ? terrain.patch_count : 0u;
    const uint64_t terrain_tris = (uint64_t)patches * TERRAIN_QUARTER_QUADS * TERRAIN_QUARTER_QUADS * 2u;
    uint64_t mesh_tris = 0;
    uint32_t clusters = 0;
    if (ctx.render_path) {
        const GeometryFeature& geo = ctx.render_path->geometry;
        if (geo.compact_raster_frame) mesh_tris = geo.compact_demand;
        clusters = geo.stats.phase1_visible + geo.stats.phase2_visible;
    }
    char line0[256];
    const float cpu_ms = ctx.frame_stats ? std::max(ctx.frame_stats->frame_avg - ctx.frame_stats->wait_avg, 0.0f) : 0.0f;
    const float gpu_ms = ctx.frame_stats ? ctx.frame_stats->gpu_avg : 0.0f;
    const auto fps = [](float p_ms) { return p_ms > 0.0f ? 1000.0f / p_ms : 0.0f; };
    std::snprintf(line0, sizeof(line0), "FPS Main: %.1f CPU: %.1f GPU: %.1f (ms: %.2f, %.2f, %.2f) - Instances: %u - Triangles: %llu - Clusters: %u - Patches: %u", fps(ms), fps(cpu_ms), fps(gpu_ms), ms, cpu_ms, gpu_ms, v.frame.instance_count + patches, (unsigned long long)(mesh_tris + terrain_tris), clusters, patches);

    drivers::DeviceDriverVulkan& dd = *ctx.renderer->dd;
    VmaBudget budgets[VK_MAX_MEMORY_HEAPS] = {};
    vmaGetHeapBudgets(dd.allocator, budgets);
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(dd.physical_device, &mem);
    uint64_t used = 0;
    uint64_t total = 0;
    for (uint32_t h = 0; h < mem.memoryHeapCount; h++) {
        if ((mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) == 0) continue;
        used += budgets[h].usage;
        total += mem.memoryHeaps[h].size;
    }
    constexpr double MB = 1024.0 * 1024.0;
    const VkPhysicalDeviceProperties& props = dd.physical_device_properties;
    char line1[320];
    std::snprintf(line1, sizeof(line1), "Vulkan %u.%u.%u.%u (%s, [%u x %u], VRAM %.1f%% %.0fMB/%.0fMB)", VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion), VK_API_VERSION_PATCH(props.apiVersion), VK_API_VERSION_VARIANT(props.apiVersion), props.deviceName, v.width, v.height, total ? 100.0 * (double)used / (double)total : 0.0, (double)used / MB, (double)total / MB);
    const float lh = ImGui::GetTextLineHeight();
    const ImVec2 at(p_pos.x + ui.space.sm, p_pos.y + ui.space.xs);
    const char* lines[2] = { line0, line1 };
    for (int i = 0; i < 2; i++) {
        const ImVec2 p(at.x, at.y + lh * (float)i);
        dl->AddText(ImVec2(p.x + 1.0f, p.y + 1.0f), ui.color.shadow_text, lines[i]);
        dl->AddText(p, ui.color.stats_text, lines[i]);
    }
}

void Viewport::_draw_image(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size)
{
    const UiStyle& ui = ui_style();
    const ViewportView& view = viewport_view();
    const bool live = play && play->active();
    const bool playing = play && play->game();
    const bool sim_mode = live && play->playing() && !playing;
    const bool selecting = !playing && (!sim_mode || view.sim_tool == SimTool::SELECT);

    uint32_t picked = PickFeature::NONE;
    float picked_depth = 0.0f;
    const bool pick_ready = ctx.render_path && ctx.scene && ctx.selection && ctx.render_path->pick.take_result(picked, picked_depth);
    if (drop.active && (pick_ready || ++drop.frames > DROP_TIMEOUT_FRAMES)) _finish_drop(ctx, picked_depth, pick_ready);
    else if (pick_ready) {
        Scene& world = *ctx.scene;
        Entity e = picked != PickFeature::NONE ? (live ? play->to_authored(picked) : world.entity_at(picked)) : ENTITY_NULL;
        const Entity root = template_root_of(world, e);
        const Entity primary = ctx.selection->primary();
        if (root != ENTITY_NULL && primary != e && primary != root && template_root_of(world, primary) != root) e = root;
        ctx.selection->clear();
        if (world.has<EntityIdComponent>(e)) ctx.selection->select(e);
    }

    const bool outline_on = selecting;
    if (ctx.render_path) ctx.render_path->outline.enabled = outline_on;
    if (outline_on && ctx.render_path && ctx.selection) {
        if (live) {
            _view_selection.clear();
            for (const Entity e : ctx.selection->entities) {
                const Entity r = play->to_runtime(e);
                if (r != ENTITY_NULL) _view_selection.push_back(r);
            }
            ctx.render_path->outline.set_selection(_view_selection.data(), (uint32_t)_view_selection.size());
            ctx.render_path->outline.source_version = 0;
        } else if (ctx.render_path->outline.source_version != ctx.selection->version) {
            ctx.render_path->outline.set_selection(ctx.selection->entities.data(), (uint32_t)ctx.selection->entities.size());
            ctx.render_path->outline.source_version = ctx.selection->version;
        }
    }
    if (outline_on && ctx.render_path && ctx.scene && ctx.selection && !ctx.selection->entities.empty()) {
        if (live) _outline_rect(ctx, ctx.render_path->outline, play->runtime, _view_selection);
        else _outline_rect(ctx, ctx.render_path->outline, *ctx.scene, ctx.selection->entities);
    }

    const uint32_t w = (uint32_t)ImClamp(p_size.x, 1.0f, 8192.0f);
    const uint32_t h = (uint32_t)ImClamp(p_size.y, 1.0f, 8192.0f);
    ctx.renderer->request_size(w, h);

    if (ctx.render_path) {
        GridFeature& grid = ctx.render_path->grid;
        grid.show_grid = !playing && ctx.template_doc;
        grid.show_axes = grid.show_grid;
        const ImVec4 gc = ui_vec4(ui.color.grid);
        const ImVec4 xc = ui_vec4(ui.color.axis_x);
        const ImVec4 zc = ui_vec4(ui.color.axis_z);
        grid.grid_color = vec4(gc.x, gc.y, gc.z, gc.w);
        grid.axis_x_color = vec4(xc.x, xc.y, xc.z, xc.w);
        grid.axis_z_color = vec4(zc.x, zc.y, zc.z, zc.w);
        ctx.render_path->lines.mask = EDITOR_LINE_MASK;
        _submit_debug_draw(ctx, live);
    }

    const char* vp_image = ctx.render_path ? ctx.render_path->ui.viewport_image(ctx.renderer->main_view.graph) : nullptr;
    RenderGraph::ImageResource* sel = vp_image ? ctx.renderer->main_view.graph.image_resource(vp_image) : nullptr;
    VkImageView sel_view = VK_NULL_HANDLE;
    if (sel && sel->image && sel->image->state.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) sel_view = sel->image->image_view;
    const VkDescriptorSet set = ctx.imgui->texture_cache.get(sel_view);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p_end(p_pos.x + p_size.x, p_pos.y + p_size.y);
    ImGui::SetCursorScreenPos(p_pos);
    ImGui::InvisibleButton("##scene_image", p_size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    const bool item_hovered = ImGui::IsItemHovered();
    if (set) dl->AddImage((ImTextureID)set, p_pos, p_end, ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    else dl->AddRectFilled(p_pos, p_end, ui.color.viewport_back);
    const bool axis_hot = !playing && _draw_axis_gizmo(ctx, p_pos, p_size, item_hovered && !popup_open_last_frame && !camera_drag.active() && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle));
    const bool image_hovered = item_hovered && !axis_hot;
    const bool image_clicked = image_hovered && ImGui::IsItemClicked(ImGuiMouseButton_Left);

    const bool gizmo_hover_ok = image_hovered && !popup_open_last_frame && !ImGui::IsMouseDown(ImGuiMouseButton_Right) && !ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    const uint8_t gizmo_parts = view_action_gizmo_parts(view.action);
    gizmo.parts = gizmo_parts;
    shape_gizmo.gizmo.parts = gizmo_parts;
    const bool gizmo_on = !playing && !sim_mode && gizmo_parts != 0;
    ImGui::PushClipRect(p_pos, p_end, true);
    const bool gizmo_hot = gizmo_on && set && _draw_gizmo(ctx, p_pos, p_size, gizmo_hover_ok);
    ImGui::PopClipRect();
    if (!gizmo_on) {
        gizmo.reset();
        shape_gizmo.reset();
    }
    const bool pick_click = selecting && !gizmo_hot && image_clicked;
    const ImVec2 mouse = ImGui::GetMousePos();
    if (!playing) _asset_drop(ctx, p_pos, p_size);
    if (view.stats) draw_stats(ctx, p_pos);
    if (ctx.editor_camera && ctx.editor_camera->fly && ImGui::GetTime() - ctx.editor_camera->speed_changed < SPEED_TOAST_S) {
        const float style_pad = ImGui::GetStyle().FramePadding.x;
        char text[32];
        std::snprintf(text, sizeof(text), "Speed %.2fx", ctx.editor_camera->speed);
        const ImVec2 ts = ImGui::CalcTextSize(text);
        const ImVec2 at(ImFloor(p_pos.x + (p_size.x - ts.x) * 0.5f), ImFloor(p_pos.y + p_size.y - ts.y - style_pad * 2.0f));
        dl->AddRectFilled(ImVec2(at.x - style_pad, at.y - style_pad * 0.5f), ImVec2(at.x + ts.x + style_pad, at.y + ts.y + style_pad * 0.5f), ui_with_alpha(ui.color.viewport_back, 0.75f));
        dl->AddText(at, ui.color.text_hi, text);
    }

    if (pick_click && ctx.render_path && !popup_open_last_frame) ctx.render_path->pick.request((mouse.x - p_pos.x) / p_size.x, 1.0f - (mouse.y - p_pos.y) / p_size.y);
    if (playing && !game_captured) {
        game_captured = true;
        cursor_lock.begin_at(p_pos.x + p_size.x * 0.5f, p_pos.y + p_size.y * 0.5f);
    }
    if (game_captured && !playing) {
        game_captured = false;
        cursor_lock.end();
    }
    if (game_captured) {
        float dx = 0.0f;
        float dy = 0.0f;
        cursor_lock.take_delta(dx, dy);
        game_look.x += dx;
        game_look.y += dy;
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    }
    if (sim_mode && view.sim_tool == SimTool::SPAWN && !popup_open_last_frame && image_hovered && image_clicked) _spawn_at_mouse(ctx, p_pos, p_size);
    if (sim_mode && view.sim_tool == SimTool::GRAB) {
        _physics_grab(ctx, p_pos, p_size, image_hovered && !popup_open_last_frame && !camera_drag.active(), image_clicked && !popup_open_last_frame);
        ImGui::PushClipRect(p_pos, ImVec2(p_pos.x + p_size.x, p_pos.y + p_size.y), true);
        _draw_grab(ctx, p_pos, p_size);
        ImGui::PopClipRect();
    } else {
        grab = {};
    }

    const bool camera_ok = !playing && !game_captured && !grab.active && gizmo.active == TransformGizmo::Handle::NONE && shape_gizmo.gizmo.active == TransformGizmo::Handle::NONE && !popup_open_last_frame;
    if (playing) camera_drag.release();
    camera_input = playing ? OrbitCamera::Input{} : camera_drag.update(image_hovered, camera_ok);
    if (!camera_ok && !camera_drag.active()) camera_input.keys = false;
    if (!game_captured) {
        if (camera_drag.active() && !cursor_lock.active) {
            cursor_lock.begin();
        }
        if (!camera_drag.active() && cursor_lock.active) cursor_lock.end();
        if (cursor_lock.active) {
            float dx = 0.0f;
            float dy = 0.0f;
            cursor_lock.take_delta(dx, dy);
            if (camera_drag.rotating) camera_input.rotate = glm::vec2(dx, dy);
            if (camera_drag.panning) camera_input.pan = glm::vec2(dx, dy);
            ImGui::SetMouseCursor(ImGuiMouseCursor_None);
        }
    }
    camera_view_height = p_size.y;
    if (ctx.render_path) {
        const bool mouse_free = !ImGui::IsAnyMouseDown() && !camera_drag.active() && !cursor_lock.active;
        const bool hover_on = outline_on && image_hovered && mouse_free && selecting && !gizmo_hot && !popup_open_last_frame && !drop.active;
        ctx.render_path->outline.set_hover(hover_on, vec2((mouse.x - p_pos.x) / p_size.x, 1.0f - (mouse.y - p_pos.y) / p_size.y));
    }
    popup_open_last_frame = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);

    if (ctx.render_path) {
        ctx.render_path->geometry.freeze = view.culling_paused;
        ctx.render_path->geometry.collect_stats = view.stats;
        ctx.render_path->geometry.wireframe = view.wireframe;
        ctx.renderer->terrain.freeze = view.culling_paused;
        ctx.render_path->debug.view = (uint32_t)std::clamp(view.debug_view, 0, DEBUG_VIEW_COUNT - 1);
    }
}

uint8_t view_action_gizmo_parts(ViewAction p_action)
{
    switch (p_action) {
        case ViewAction::MOVE: return TransformGizmo::PART_MOVE;
        case ViewAction::ROTATE: return TransformGizmo::PART_ROTATE;
        case ViewAction::SCALE: return TransformGizmo::PART_SCALE;
        case ViewAction::ALL: return TransformGizmo::PART_ALL;
        default: return 0;
    }
}

vec3 Viewport::_mouse_ray(const EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size) const
{
    const Camera& cam = ctx.renderer->main_view.camera;
    const ImVec2 mouse = ImGui::GetMousePos();
    const float u = std::clamp((mouse.x - p_pos.x) / p_size.x, 0.0f, 1.0f);
    const float v = std::clamp((mouse.y - p_pos.y) / p_size.y, 0.0f, 1.0f);
    const float tan_half = std::tan(cam.fov_y * 0.5f);
    const float aspect = p_size.x / std::max(p_size.y, 1.0f);
    return normalize(cam.forward() + cam.right() * ((u * 2.0f - 1.0f) * tan_half * aspect) + cam.up() * ((1.0f - v * 2.0f) * tan_half));
}

bool Viewport::_grab_body(EditorContext& ctx, uint64_t p_key, PhysicsBodyId& r_body) const
{
    const PhysicsSystem& ps = ctx.play->physics_system;
    const auto it = ps.bodies.find(p_key);
    if (it == ps.bodies.end() || it->second.motion != PhysicsMotion::DYNAMIC || it->second.frozen || !it->second.id.valid()) return false;
    if (!std::isfinite(ps.physics.body_mass(it->second.id))) return false;
    r_body = it->second.id;
    return true;
}

void Viewport::_physics_grab(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size, bool p_hovered, bool p_clicked)
{
    grab.hover = false;
    if (!ctx.play || !ctx.play->active() || !ctx.renderer || p_size.x < 1.0f || p_size.y < 1.0f) {
        grab = {};
        return;
    }
    PhysicsWorld& physics = ctx.play->physics_system.physics;
    if (!physics.initialized()) {
        grab = {};
        return;
    }
    const Camera& cam = ctx.renderer->main_view.camera;
    const vec3 dir = _mouse_ray(ctx, p_pos, p_size);

    if (grab.active) {
        PhysicsBodyId body;
        vec3 position;
        quat rotation;
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left) || !_grab_body(ctx, grab.key, body) || body != grab.body || !physics.get_transform(body, position, rotation)) {
            grab.active = false;
            return;
        }
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel != 0.0f) grab.distance = std::max(grab.distance * std::pow(GRAB_WHEEL_STEP, wheel), GRAB_MIN_DISTANCE);
        grab.anchor = position + rotation * grab.local_anchor;
        grab.target = cam.position + dir * grab.distance;
        const float dt = ImGui::GetIO().DeltaTime;
        const float mass = physics.body_mass(body);
        vec3 desired = (grab.target - grab.anchor) * GRAB_STIFFNESS;
        const float speed = length(desired);
        if (speed > GRAB_MAX_SPEED) desired *= GRAB_MAX_SPEED / speed;
        const vec3 change = desired - physics.point_velocity(body, grab.anchor);
        const vec3 impulse = (change * GRAB_RESPONSE - physics.gravity() * dt) * mass;
        if (std::isfinite(impulse.x) && std::isfinite(impulse.y) && std::isfinite(impulse.z)) physics.add_impulse_at(body, impulse, grab.anchor);
        return;
    }

    if (!p_hovered) return;
    PhysicsHit hit;
    if (!physics.raycast(cam.position, dir, cam.far_z, hit)) return;
    PhysicsBodyId body;
    if (!_grab_body(ctx, hit.user_data, body)) return;
    grab.hover = true;
    grab.hover_point = hit.position;
    if (!p_clicked) return;
    vec3 position;
    quat rotation;
    if (!physics.get_transform(body, position, rotation)) return;
    grab.active = true;
    grab.key = hit.user_data;
    grab.body = body;
    grab.local_anchor = inverse(rotation) * (hit.position - position);
    grab.anchor = hit.position;
    grab.target = hit.position;
    grab.distance = std::max(hit.distance, GRAB_MIN_DISTANCE);
}

void Viewport::_draw_grab(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size) const
{
    if (!grab.active && !grab.hover) return;
    const Camera& cam = ctx.renderer->main_view.camera;
    const mat4 view_proj = cam.view_proj(p_size.x / std::max(p_size.y, 1.0f));
    const auto project = [&](vec3 p_world, ImVec2& r_screen) {
        const vec4 clip = view_proj * vec4(p_world, 1.0f);
        if (clip.w <= cam.near_z) return false;
        r_screen = ImVec2(p_pos.x + (clip.x / clip.w * 0.5f + 0.5f) * p_size.x, p_pos.y + (0.5f - clip.y / clip.w * 0.5f) * p_size.y);
        return true;
    };
    const UiStyle& ui = ui_style();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 white = IM_COL32(255, 255, 255, 230);
    const ImU32 yellow = IM_COL32(255, 225, 40, 255);
    const float t = ui.stroke.thin;
    if (grab.active) {
        ImVec2 a, b;
        const bool has_a = project(grab.anchor, a);
        const bool has_b = project(grab.target, b);
        if (has_a && has_b) dl->AddLine(a, b, white, t * 1.5f);
        const auto marker = [&](ImVec2 p_at) {
            const float r = GRAB_MARKER_PX;
            dl->AddCircle(p_at, r, yellow, 16, t * 1.5f);
            dl->AddLine(ImVec2(p_at.x - r * 1.5f, p_at.y), ImVec2(p_at.x + r * 1.5f, p_at.y), yellow, t);
            dl->AddLine(ImVec2(p_at.x, p_at.y - r * 1.5f), ImVec2(p_at.x, p_at.y + r * 1.5f), yellow, t);
        };
        if (has_a) marker(a);
        if (has_b) marker(b);
        return;
    }
    ImVec2 c;
    if (!project(grab.hover_point, c)) return;
    const float r = GRAB_SPHERE_PX;
    dl->AddCircle(c, r, white, 24, t * 1.5f);
    dl->AddEllipse(c, ImVec2(r, r * 0.35f), white, 0.0f, 24, t);
    dl->AddEllipse(c, ImVec2(r * 0.35f, r), white, 0.0f, 24, t);
}

void Viewport::_spawn_at_mouse(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size)
{
    if (!ctx.play || !ctx.play->active() || !ctx.renderer || p_size.x < 1.0f || p_size.y < 1.0f) return;
    const Camera& cam = ctx.renderer->main_view.camera;
    const vec3 dir = _mouse_ray(ctx, p_pos, p_size);
    vec3 ground = cam.position + dir * ShapeSpawner::MISS_DISTANCE;
    const PhysicsWorld& physics = ctx.play->physics_system.physics;
    PhysicsHit hit;
    if (physics.initialized() && physics.raycast(cam.position, dir, cam.far_z, hit)) ground = hit.position;
    spawner.spawn(ctx.play->runtime, viewport_view().spawn_shape, ground);
}

void Viewport::_asset_drop(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size)
{
    if (!ctx.scene || !ctx.selection) return;
    if (!ImGui::BeginDragDropTargetCustom(ImRect(p_pos, ImVec2(p_pos.x + p_size.x, p_pos.y + p_size.y)), ImGui::GetID("##asset_drop"))) return;
    if (const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(AssetDragPayload::TYPE, ImGuiDragDropFlags_AcceptPeekOnly)) {
        const AssetDragPayload& asset = *(const AssetDragPayload*)peek->Data;
        const bool template_ok = asset.type == AssetType::TEMPLATE && !ctx.template_doc;
        if ((asset.type == AssetType::MESH || template_ok) && asset.guid.valid() && ImGui::AcceptDragDropPayload(AssetDragPayload::TYPE)) {
            const Camera& cam = ctx.renderer->main_view.camera;
            const ImVec2 mouse = ImGui::GetMousePos();
            const float u = std::clamp((mouse.x - p_pos.x) / p_size.x, 0.0f, 1.0f);
            const float v = std::clamp((mouse.y - p_pos.y) / p_size.y, 0.0f, 1.0f);
            const float tan_half = std::tan(cam.fov_y * 0.5f);
            const float aspect = p_size.x / std::max(p_size.y, 1.0f);
            drop.active = true;
            drop.is_template = asset.type == AssetType::TEMPLATE;
            drop.guid = asset.guid;
            drop.origin = cam.position;
            drop.direction = normalize(cam.forward() + cam.right() * ((u * 2.0f - 1.0f) * tan_half * aspect) + cam.up() * ((1.0f - v * 2.0f) * tan_half));
            drop.frames = 0;
            if (ctx.render_path) ctx.render_path->pick.request(u, 1.0f - v);
        }
    }
    ImGui::EndDragDropTarget();
}

void Viewport::_finish_drop(EditorContext& ctx, float p_depth, bool p_hit)
{
    drop.active = false;
    if (!ctx.scene || !ctx.selection) return;
    const Camera& cam = ctx.renderer->main_view.camera;
    float distance = SPAWN_DISTANCE;
    if (p_hit && p_depth > 0.0f) {
        const float view_z = (cam.near_z * cam.far_z) / (p_depth * (cam.far_z - cam.near_z) + cam.near_z);
        distance = view_z / std::max(dot(drop.direction, cam.forward()), 1e-4f);
    }
    const vec3 position = drop.origin + drop.direction * distance;
    if (drop.is_template) editor_spawn_template(ctx, drop.guid, ENTITY_NULL, &position);
    else editor_spawn(ctx, SpawnType::MESH, ENTITY_NULL, drop.guid, &position);
}

bool Viewport::_draw_axis_gizmo(EditorContext& ctx, ImVec2 p_pos, ImVec2 p_size, bool p_hover_ok)
{
    static constexpr float RADIUS = 46.0f;
    static constexpr float MARGIN = 10.0f;
    static constexpr float BALL = 9.0f;
    static constexpr float NEG_BALL = 7.0f;
    static constexpr float AXIS_LEN = 0.78f;
    static constexpr float DRAG_PX = 3.0f;

    OrbitCamera* orbit = ctx.editor_camera;
    if (!orbit || p_size.x < RADIUS * 3.0f || p_size.y < RADIUS * 3.0f) return false;
    const UiStyle& ui = ui_style();
    const ImVec2 c(ImFloor(p_pos.x + p_size.x - MARGIN - RADIUS), ImFloor(p_pos.y + MARGIN + RADIUS));
    const ImVec2 mouse = ImGui::GetMousePos();
    const float mdx = mouse.x - c.x;
    const float mdy = mouse.y - c.y;
    const bool over = mdx * mdx + mdy * mdy <= RADIUS * RADIUS;

    const glm::mat3 rot = glm::mat3(ctx.renderer->main_view.camera.view());
    const glm::vec3 axes[3] = { glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.0f, 0.0f, 1.0f) };
    const ImU32 colors[3] = { ui.color.axis_x, ui.color.axis_y, ui.color.axis_z };
    static const char* labels[3] = { "X", "Y", "Z" };

    struct Ball { ImVec2 p; float depth; int axis; bool positive; };
    Ball balls[6];
    for (int i = 0; i < 3; i++) {
        const glm::vec3 v = rot * axes[i];
        const float len = RADIUS - BALL - 2.0f;
        balls[i * 2] = { ImVec2(c.x + v.x * len, c.y - v.y * len), v.z, i, true };
        balls[i * 2 + 1] = { ImVec2(c.x - v.x * len, c.y + v.y * len), -v.z, i, false };
    }
    std::sort(std::begin(balls), std::end(balls), [](const Ball& a, const Ball& b) { return a.depth < b.depth; });

    int hot = -1;
    if (over && p_hover_ok) {
        float best = FLT_MAX;
        for (int i = 0; i < 6; i++) {
            const float r = balls[i].positive ? BALL : NEG_BALL;
            const float dx = mouse.x - balls[i].p.x;
            const float dy = mouse.y - balls[i].p.y;
            const float d = dx * dx + dy * dy;
            if (d <= (r + 2.0f) * (r + 2.0f) && d <= best) {
                best = d;
                hot = i;
            }
        }
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    if ((over && p_hover_ok) || axis_dragging) dl->AddCircleFilled(c, RADIUS, ui_with_alpha(ui.color.text_hi, 0.12f), 48);
    for (int i = 0; i < 6; i++) {
        const Ball& b = balls[i];
        const ImU32 col = colors[b.axis];
        const bool lit = i == hot;
        if (b.positive) {
            const ImVec2 end(c.x + (b.p.x - c.x) * AXIS_LEN, c.y + (b.p.y - c.y) * AXIS_LEN);
            dl->AddLine(c, end, col, 2.0f);
            dl->AddCircleFilled(b.p, BALL, col, 24);
            if (lit) dl->AddCircle(b.p, BALL, ui.color.text_hi, 24, 1.5f);
            const ImVec2 ts = ImGui::CalcTextSize(labels[b.axis]);
            dl->AddText(ImVec2(ImFloor(b.p.x - ts.x * 0.5f), ImFloor(b.p.y - ts.y * 0.5f)), lit ? ui.color.text_hi : IM_COL32(0, 0, 0, 255), labels[b.axis]);
        } else {
            dl->AddCircleFilled(b.p, NEG_BALL, ui_with_alpha(col, lit ? 0.9f : 0.35f), 24);
            dl->AddCircle(b.p, NEG_BALL, col, 24, 1.0f);
        }
    }

    if (over && p_hover_ok && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        axis_dragging = true;
        axis_moved = false;
        axis_press = hot >= 0 ? balls[hot].axis * 2 + (balls[hot].positive ? 0 : 1) : -1;
    }
    if (axis_dragging) {
        const ImGuiIO& io = ImGui::GetIO();
        if (io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= DRAG_PX * DRAG_PX) axis_moved = true;
        if (axis_moved && (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f)) orbit->rotate(io.MouseDelta.x, io.MouseDelta.y);
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (!axis_moved && axis_press >= 0) {
                const glm::vec3 dir = axes[axis_press / 2] * (axis_press % 2 ? -1.0f : 1.0f);
                orbit->look_from(orbit->target + dir * orbit->distance, orbit->target);
            }
            axis_dragging = false;
            axis_press = -1;
        }
        return true;
    }
    return over && p_hover_ok;
}

void Viewport::draw(EditorContext& ctx, ImVec2 p_min, ImVec2 p_max)
{
    const UiStyle& ui = ui_style();
    const float bar_h = ui.row;
    if (p_max.y - p_min.y < bar_h + 2.0f || p_max.x - p_min.x < 2.0f) return;

    const ImVec2 bar_min = p_min;
    const ImVec2 bar_max(p_max.x, bar_min.y + bar_h);
    ImGui::GetWindowDrawList()->AddRectFilled(bar_min, bar_max, ui.color.view_bar);
    draw_bar(bar_min, bar_max);

    const bool live = play && play->active();
    const float border = ui.viewport.play_border;
    const ImVec2 img_min(p_min.x, bar_max.y);
    _draw_image(ctx, img_min, ImVec2(ImMax(1.0f, p_max.x - img_min.x), ImMax(1.0f, p_max.y - img_min.y)));
    if (live) ImGui::GetWindowDrawList()->AddRect(ImVec2(p_min.x + border * 0.5f, bar_max.y + border * 0.5f), ImVec2(p_max.x - border * 0.5f, p_max.y - border * 0.5f), ui.color.play_border, 0.0f, 0, border);
}

}
