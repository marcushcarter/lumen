#include <core/game/entity_debug.h>
#include <core/animation/bone_debug.h>
#include <core/project/project.h>
#include <core/rendering/renderer.h>
#include <core/scene/camera.h>
#include <algorithm>
#include <cmath>
#include <unordered_set>

namespace hh {

static constexpr float COLLISION_DEBUG_RANGE = 60.0f;
static constexpr float BONES_DEBUG_RANGE = 40.0f;
static constexpr float NEARBY_CULL_RADIUS = 2.0f;
static constexpr float NEARBY_MAX_ASPECT = 2.5f;

static void _build_edges(const CollisionMeshCache::Entry& p_entry)
{
    p_entry.edges_built = true;
    p_entry.edges.clear();
    const std::vector<uint32_t>& idx = p_entry.data.indices;
    std::unordered_set<uint64_t> seen;
    seen.reserve(idx.size());
    for (size_t i = 0; i + 2 < idx.size(); i += 3) {
        for (uint32_t k = 0; k < 3; k++) {
            uint32_t a = idx[i + k];
            uint32_t b = idx[i + (k + 1) % 3];
            if (a > b) std::swap(a, b);
            if (!seen.insert(((uint64_t)a << 32) | b).second) continue;
            p_entry.edges.push_back(a);
            p_entry.edges.push_back(b);
        }
    }
}

static void _draw_triangles(DebugDraw& r_draw, const mat4& p_transform, const CollisionMeshCache::Entry& p_entry, const DebugDraw::Style& p_style)
{
    if (!p_entry.edges_built) _build_edges(p_entry);
    r_draw.indexed_lines(p_entry.data.vertices.data(), p_entry.edges.data(), (uint32_t)p_entry.edges.size(), p_transform, p_style);
}

static const CollisionMeshCache::Entry* _model_collision(const Scene& p_scene, Entity p_entity, const EntityDebugSource& p_source)
{
    if (!p_source.meshes || !p_source.project) return nullptr;
    const MeshInstanceComponent* m = p_scene.try_get<MeshInstanceComponent>(p_entity);
    const uint32_t mesh_index = m ? p_source.renderer.mesh_slots.mesh_index(m->mesh) : UINT32_MAX;
    if (!p_source.renderer.geometry.get(mesh_index)) return nullptr;
    const Guid mesh = p_source.renderer.geometry.mesh_guids[mesh_index];
    return p_source.meshes->get(mesh, p_source.project->content_path(mesh));
}

static void _draw_collision(DebugDraw& r_draw, const Scene& p_scene, Entity p_entity, const EntityDebugSource& p_source)
{
    if (const CollisionComponent* collision = p_scene.try_get<CollisionComponent>(p_entity)) {
        const mat4 world = p_scene.world_matrix(p_entity);
        const DebugDraw::Style style{ .color = collision_color(*collision), .category = DebugCategory::COLLISION };
        if (collision->source == CollisionSource::MESH) {
            if (const CollisionMeshCache::Entry* model = _model_collision(p_scene, p_entity, p_source)) {
                if (model->data.type == CollisionType::HULL) _draw_triangles(r_draw, world, *model, style);
                else if (model->data.type != CollisionType::MESH) debug_draw_collision(r_draw, world, model->data, style);
                else if (collision->motion != PhysicsMotion::STATIC) _draw_triangles(r_draw, world, *model, style);
            }
        } else {
            for (uint32_t i = 0; i < std::min(collision->shape_count, COLLISION_MAX_SHAPES); i++) debug_draw_collision_shape(r_draw, world, collision->shapes[i], style);
        }
    }
    if (const MovementComponent* movement = p_scene.try_get<MovementComponent>(p_entity)) {
        const vec3 feet = vec3(p_scene.world_matrix(p_entity)[3]);
        const float r = movement->radius;
        const float top = std::max(movement->height - r, r);
        r_draw.capsule(feet + vec3(0.0f, r, 0.0f), feet + vec3(0.0f, top, 0.0f), r, DebugDraw::Style{ .category = DebugCategory::COLLISION });
    }
}

void debug_draw_entity(DebugDraw& r_draw, const Scene& p_scene, Entity p_entity, const EntityDebugSource& p_source, uint32_t p_kinds)
{
    if (!p_scene.valid(p_entity) || p_scene.has<DisabledTag>(p_entity)) return;
    if (p_kinds & ENTITY_DEBUG_COLLISION) _draw_collision(r_draw, p_scene, p_entity, p_source);
    if (p_kinds & ENTITY_DEBUG_BONES) debug_draw_entity_bones(r_draw, p_scene, p_source.renderer, p_entity);
}

void debug_draw_entities(DebugDraw& r_draw, const Scene& p_scene, const std::vector<Entity>& p_entities, const EntityDebugSource& p_source, uint32_t p_kinds)
{
    if (p_kinds == 0) return;
    for (const Entity e : p_entities) debug_draw_entity(r_draw, p_scene, e, p_source, p_kinds);
}

void debug_draw_nearby(DebugDraw& r_draw, const Scene& p_scene, const EntityDebugSource& p_source, uint32_t p_kinds, const Camera& p_camera)
{
    if (p_kinds == 0) return;
    const vec3 eye = p_camera.position;
    const vec3 forward = normalize(p_camera.forward());
    const float half_diag = std::atan(std::tan(p_camera.fov_y * 0.5f) * std::sqrt(1.0f + NEARBY_MAX_ASPECT * NEARBY_MAX_ASPECT));
    const float cos_cone = std::cos(std::min(half_diag, glm::half_pi<float>()));
    const float sin_cone = std::sin(std::min(half_diag, glm::half_pi<float>()));
    const auto visible = [&](const vec3& p_pos, float p_range) {
        const vec3 d = p_pos - eye;
        const float dist2 = dot(d, d);
        if (dist2 > p_range * p_range) return false;
        const float along = dot(d, forward);
        if (along < -NEARBY_CULL_RADIUS) return false;
        const float side = std::sqrt(std::max(dist2 - along * along, 0.0f));
        return along * sin_cone - side * cos_cone >= -NEARBY_CULL_RADIUS || dist2 <= NEARBY_CULL_RADIUS * NEARBY_CULL_RADIUS;
    };
    p_scene.view<TransformComponent>(Exclude<DisabledTag>{}, [&](Entity p_entity, const TransformComponent&) {
        const vec3 pos = vec3(p_scene.world_matrix(p_entity)[3]);
        uint32_t kinds = 0;
        if ((p_kinds & ENTITY_DEBUG_COLLISION) && visible(pos, COLLISION_DEBUG_RANGE)) kinds |= ENTITY_DEBUG_COLLISION;
        if ((p_kinds & ENTITY_DEBUG_BONES) && visible(pos, BONES_DEBUG_RANGE)) kinds |= ENTITY_DEBUG_BONES;
        if (kinds) debug_draw_entity(r_draw, p_scene, p_entity, p_source, kinds);
    });
}

void debug_draw_scene(DebugDraw& r_draw, const Scene& p_scene, const EntityDebugSource& p_source, uint32_t p_kinds)
{
    if (p_kinds == 0) return;
    p_scene.view<TransformComponent>(Exclude<DisabledTag>{}, [&](Entity p_entity, const TransformComponent&) { debug_draw_entity(r_draw, p_scene, p_entity, p_source, p_kinds); });
}

}
