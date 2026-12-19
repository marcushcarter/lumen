#pragma once
#include <core/assets/mesh.h>
#include <core/base/error.h>
#include <glm/glm.hpp>
#include <toml++/toml.hpp>
#include <filesystem>
#include <string>
#include <vector>
#include <cstdint>
#include <editor/assets/import/asset_import_tracker.h>
#include <assimp/ProgressHandler.hpp>

struct aiScene;

namespace hh {

struct EditorContext;

inline constexpr float COLLISION_DEFAULT_ERROR = 0.02f;
inline constexpr float COLLISION_DEFAULT_MIN_FEATURE = 0.15f;
inline constexpr int32_t COLLISION_ALL_SLOTS = -1;

struct CollisionShapeSettings
{
    std::string name;
    CollisionType type = CollisionType::BOX;
    glm::vec3 position = glm::vec3(0.0f);
    glm::vec3 rotation = glm::vec3(0.0f);
    glm::vec3 half_extents = glm::vec3(0.5f);
    float radius = 0.5f;
    float half_height = 0.5f;
    float top_radius = 0.25f;
    int32_t slot = COLLISION_ALL_SLOTS;
    float error = COLLISION_DEFAULT_ERROR;
    float min_feature = COLLISION_DEFAULT_MIN_FEATURE;
    bool exclude_masked = true;

    bool generated() const { return type == CollisionType::MESH || type == CollisionType::HULL; }
    bool operator==(const CollisionShapeSettings&) const = default;
};

struct CollisionSettings
{
    static constexpr float DEFAULT_ERROR = COLLISION_DEFAULT_ERROR;
    static constexpr float DEFAULT_MIN_FEATURE = COLLISION_DEFAULT_MIN_FEATURE;

    CollisionType type = CollisionType::MESH;
    float error = DEFAULT_ERROR;
    float min_feature = DEFAULT_MIN_FEATURE;
    bool exclude_masked = true;
    std::vector<CollisionShapeSettings> shapes;

    bool operator==(const CollisionSettings&) const = default;
};

bool collision_settings_empty(const CollisionSettings& p_settings);
bool collision_settings_generated(const CollisionSettings& p_settings);
CollisionShapeSettings collision_generated_shape(CollisionType p_type, int32_t p_slot);
void collision_settings_read(const toml::table& p_import, CollisionSettings& r_settings);
void collision_settings_write(toml::table& r_import, const CollisionSettings& p_settings);
CollisionShape collision_shape_cook(const CollisionShapeSettings& p_shape);
CollisionShapeSettings collision_shape_from(const Collision& p_collision);

struct CollisionCooker
{
    static constexpr int MAX_HULL_VERTICES = 256;
    static constexpr float MIN_PRIMITIVE_SIZE = 0.001f;

    static bool build(const aiScene* p_scene, const CollisionSettings& p_settings, const glm::mat4& p_import, Collision& r_collision);
    static bool has_collision(const std::filesystem::path& p_lmesh);
    static Error reimport(EditorContext& ctx, const std::filesystem::path& p_lmesh, const CollisionSettings& p_settings);
    static Error write_shapes(EditorContext& ctx, const std::filesystem::path& p_lmesh, const CollisionSettings& p_settings);
};

using namespace glm;

struct ImportStep;

struct SdfCooker
{
    static constexpr float VOXEL = 0.25f;
    static constexpr float PAD_VOXELS = 2.0f;
    static constexpr float SEED_VOXELS = 1.5f;
    static constexpr uint32_t MAX_AXIS = 192;
    static constexpr uint64_t MAX_SAMPLES = 2ull * 1024 * 1024;
    static constexpr uint32_t SOURCE_MAX_TRIS = 256u * 1024;
    static constexpr float SOURCE_ERROR_VOXELS = 0.25f;
    static constexpr float VOXEL_GROWTH = 1.05f;
    static constexpr float UNITS_PER_VOXEL = 64.0f;
    static constexpr uint32_t SWEEP_ROUNDS = 2;
    static constexpr uint32_t MAX_THREADS = 16;
    static constexpr uint32_t PROGRESS_TRIS = 1024;
    static constexpr uint32_t PROGRESS_POLL_MS = 15;

    struct Stats {
        float voxel = 0.0f;
        uvec3 dims = uvec3(0);
        uint32_t source_tris = 0;
        uint32_t words = 0;
    };

    static std::vector<uint32_t> bake(const std::vector<vec3>& p_positions, const std::vector<uint32_t>& p_vertex_slots, const std::vector<uint32_t>& p_indices, const ImportStep* p_step, Stats& r_stats);
};

struct Project;
struct EditorContext;

struct AssimpImportProgress : Assimp::ProgressHandler
{
    ImportStep step;

    bool Update(float p_percentage) override {
        if (p_percentage >= 0.0f) step.report(p_percentage);
        return !step.cancelled();
    }
};

struct MeshCooker
{
    static constexpr float GATHER_SHARE = 0.1f;
    static constexpr float BUILD_END = 0.45f;
    static constexpr float SDF_END = 0.97f;
    static constexpr float SDF_MIN_RADIUS = 0.3f;
    static constexpr uint32_t MIN_CLUSTER_VERTS = 3;
    static constexpr uint32_t MIN_CLUSTER_TRIS = 1;
    static constexpr uint32_t MIN_GROUP_SIZE = 2;
    static constexpr uint32_t MAX_LOD_LEVELS = 16;

    struct CookSettings {
        MeshDagLevel dag_level = MeshDagLevel::CLUSTERED_DAG;
        vec3 translation = vec3(0.0f);
        vec3 rotation = vec3(0.0f);
        float scale = 1.0f;
        bool load_skeleton = true;
        bool generate_materials = true;
        CollisionSettings collision;
        uint32_t max_verts = 64;
        uint32_t max_tris = 64;
        uint32_t group_size = 8;
        uint32_t max_levels = 10;
    };

    struct Job {
        std::filesystem::path source;
        std::filesystem::path dst_lmesh;
        std::filesystem::path content_bin;
        Guid guid;
        CookSettings settings;
        const Skeleton* skeleton_data = nullptr;
        std::vector<uint8_t> collision;
        std::vector<Guid> materials;
        ImportStep step;
    };

    static unsigned import_flags();
    static mat4 import_matrix(const CookSettings& p_settings);
    static bool load_settings(const std::filesystem::path& p_lmesh, CookSettings& r_settings, std::filesystem::path& r_source);
    static std::vector<uint32_t> material_slots(const aiScene* p_scene);
    static Error cook_scene(const Job& p_job, const aiScene* p_scene);
};

struct SkeletonCooker
{
    static bool build(const aiScene* p_scene, const MeshCooker::CookSettings& p_settings, Skeleton& r_skeleton);
};

}
