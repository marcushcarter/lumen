#pragma once
#include <cstdint>
#include <string>
#include <filesystem>
#include <vector>
#include <core/assets/guid.h>
#include <type_traits>
#include <core/base/enum_flags.h>
#include <glm/glm.hpp>
#include <core/base/error.h>
#include <glm/gtc/quaternion.hpp>
#include <string_view>

namespace hh {

using namespace glm;

enum class MeshDagLevel : uint8_t { FLAT, CLUSTERED, CLUSTERED_DAG };

const char* mesh_dag_level_name(MeshDagLevel p_level);
MeshDagLevel mesh_dag_level_from_name(const std::string& p_name, MeshDagLevel p_fallback);

enum class MeshFlags : uint32_t { NONE = 0, SKINNED = 1u << 0, WIDE_SLOTS = 1u << 1 };
HH_ENUM_FLAGS(MeshFlags)

static constexpr uint32_t CLUSTER_GROUP_NONE = 0xffffffffu;
static constexpr uint32_t MESH_VERSION = 16;

static constexpr uint32_t MESH_CLUSTER_MAX_TRIS = 256;
static constexpr uint32_t MESH_CLUSTER_MAX_VERTS = 256;
static constexpr uint32_t MESH_LOCAL_SLOT_OVERFLOW = 255;
static constexpr uint32_t MESH_CLUSTER_SLOT_MIXED = 0xFFFFFFFFu;
static constexpr uint32_t MESH_PAGE_BYTES = 64u * 1024;
static constexpr uint32_t MESH_PART_MAX_CLUSTERS = 32;
static constexpr uint32_t MESH_NODE_FANOUT = 16;
static constexpr uint32_t MESH_NODE_INNER = 0xFFFFFFFFu;

struct Vertex
{
    u16vec3 position;
    i16vec2 normal;
    u16vec2 uv;
};

struct VertexPosition
{
    u16vec3 position;
    uint16_t _pad;
};

struct VertexAttributes
{
    i16vec2 normal;
    u16vec2 uv;
};

static_assert(sizeof(VertexPosition) == 8 && sizeof(VertexAttributes) == 8, "vertex streams must stay 8 B (one aligned 64-bit GPU load)");

struct ClusterVertex
{
    VertexPosition position;
    VertexAttributes attributes;
};

static_assert(sizeof(ClusterVertex) == 16, "ClusterVertex must match the GPU cluster vertex stride");

static constexpr uint32_t MESH_MAX_JOINTS = 256;

struct SkinVertex
{
    u8vec4 joints;
    u8vec4 weights;
};

struct Cluster
{
    uint32_t index_base;
    uint32_t index_count;
    vec4 cull_sphere;
    uint32_t self_group;
    uint32_t parent_group;
};

struct ClusterGroup
{
    vec4 sphere;
    float error;
    uint32_t level;
};

struct MeshPayloadHeader
{
    uint32_t flags;
    uint32_t slot_count;
    uint32_t source_vertex_count;
    uint32_t lod0_tri_count;
    uint32_t cluster_count;
    uint32_t tri_count;
    uint32_t vertex_count;
    uint32_t group_count;
    uint32_t node_count;
    uint32_t page_count;
    uint32_t root_page_count;
    uint32_t level_count;
    uint32_t section_count;
    uint32_t group_child_page_count;
    uint32_t _pad[2];
    vec3 pos_min, pos_extent;
    vec2 uv_min, uv_extent;
    vec4 bounds_sphere;
};

static_assert(sizeof(MeshPayloadHeader) == 120, "MeshPayloadHeader layout changed");
static_assert(std::is_trivially_copyable_v<MeshPayloadHeader>, "must be blittable");

struct MeshCluster
{
    vec4 cull_sphere;
    uint32_t self_group;
    uint32_t parent_group;
    uint32_t tri_offset;
    uint32_t vertex_offset;
    uint32_t tri_count;
    uint32_t vertex_count;
    uint32_t slot;
    uint32_t bounds[3];
};

static_assert(sizeof(MeshCluster) == 56, "MeshCluster layout changed");

struct MeshPage
{
    uint64_t offset;
    uint32_t size;
    uint32_t cluster_first;
    uint32_t cluster_count;
    uint32_t tri_first;
    uint32_t tri_count;
    uint32_t vertex_first;
    uint32_t vertex_count;
    uint32_t tri_bytes;
    uint32_t vertex_bytes;
    uint32_t skin_bytes;
};

static_assert(sizeof(MeshPage) == 48, "MeshPage layout changed");

struct MeshNode
{
    vec4 cull_sphere;
    vec4 lod_sphere;
    float max_parent_error;
    uint32_t first;
    uint32_t count;
    uint32_t page;
};

static_assert(sizeof(MeshNode) == 48, "MeshNode layout changed");

enum class MeshSectionType : uint32_t { RASTER_RESIDENT = 1, RASTER_PAGES = 2, COLLISION = 5, JOINT_BOXES = 6, SKELETON = 8, MATERIALS = 9, SDF = 11 };

static constexpr uint32_t MESH_SDF_HEADER_WORDS = 8;
static constexpr uint32_t MESH_SDF_MAX_AXIS = 1023;
static constexpr uint32_t MESH_SDF_DISTANCE_MASK = 0xFFFFu;
static constexpr uint32_t MESH_SDF_SLOT_SHIFT = 16;

struct MeshSdfHeader
{
    vec3 origin;
    float voxel;
    uint32_t dims;
    uint32_t data_offset;
    float unit;
    uint32_t _pad;
};

static_assert(sizeof(MeshSdfHeader) == MESH_SDF_HEADER_WORDS * 4, "MeshSdfHeader must match the GPU mesh SDF header");

constexpr uint32_t mesh_sdf_pack_dims(uvec3 p_d) { return p_d.x | (p_d.y << 10) | (p_d.z << 20); }
constexpr uvec3 mesh_sdf_unpack_dims(uint32_t p_v) { return uvec3(p_v & 0x3FFu, (p_v >> 10) & 0x3FFu, (p_v >> 20) & 0x3FFu); }

struct MeshJointBox
{
    vec3 min;
    vec3 max;
    uint32_t slots;
};

static_assert(sizeof(MeshJointBox) == 28, "MeshJointBox layout changed");

struct MeshSection
{
    MeshSectionType type;
    uint32_t _pad;
    uint64_t offset;
    uint64_t size;
};

static_assert(sizeof(MeshSection) == 24, "MeshSection layout changed");

static constexpr uint32_t MESH_RIG_ALIGN = 16;

struct MeshRigHeader
{
    Guid skeleton;
    uint32_t joint_count;
    uint32_t name_bytes;
};

static_assert(sizeof(MeshRigHeader) == 16, "MeshRigHeader layout changed");

struct MeshRig
{
    Guid skeleton;
    std::vector<std::string> joints;
    std::vector<mat4> inverse_binds;
};

struct MeshSource
{
    std::vector<VertexPosition> positions;
    std::vector<VertexAttributes> attributes;
    std::vector<SkinVertex> skin;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> tri_slots;
    std::vector<Cluster> clusters;
    std::vector<ClusterGroup> groups;
    uint32_t slot_count = 0;
    vec3 pos_min = vec3(0.0f), pos_extent = vec3(0.0f);
    vec2 uv_min = vec2(0.0f), uv_extent = vec2(0.0f);
    vec4 bounds_sphere = vec4(0.0f);
    MeshRig rig;
};

struct MeshData
{
    MeshPayloadHeader header{};
    MeshRig rig;
    std::vector<MeshSection> sections;
    std::vector<ClusterGroup> groups;
    std::vector<MeshNode> nodes;
    std::vector<MeshPage> pages;
    std::vector<MeshCluster> clusters;
    std::vector<uint32_t> group_child_first;
    std::vector<uint32_t> group_child_pages;
    std::vector<uint32_t> local_tris;
    std::vector<ClusterVertex> vertices;
    std::vector<SkinVertex> skin;
    std::vector<uint32_t> tri_slots;
    std::vector<uint8_t> skeleton;
    std::vector<uint8_t> collision;
    std::vector<MeshJointBox> joint_boxes;
    std::vector<uint32_t> sdf;

    bool skinned() const { return (header.flags & (uint32_t)MeshFlags::SKINNED) != 0; }
    bool wide_slots() const { return (header.flags & (uint32_t)MeshFlags::WIDE_SLOTS) != 0; }
    bool has_page_data() const { return local_tris.size() == header.tri_count && vertices.size() == header.vertex_count; }
};

struct MeshPageData
{
    std::vector<uint32_t> tris;
    std::vector<ClusterVertex> vertices;
    std::vector<SkinVertex> skin;
    std::vector<uint32_t> tri_slots;
};

static constexpr uint32_t MESH_NORMAL_BITS = 12;
static constexpr uint32_t MESH_WEIGHT_BITS = 8;
static constexpr uint32_t MESH_STREAM_PAD_WORDS = 2;
static constexpr uint32_t MESH_CONE_NONE = 0x7F000000u;

struct MeshClusterStreams
{
    uint32_t position;
    uint32_t attribute;
    uint32_t skin;
    uint32_t pos_lo_xy;
    uint32_t pos_lo_z_count;
    uint32_t uv_lo;
    uint32_t bits;
    uint32_t skin_format;
};

static_assert(sizeof(MeshClusterStreams) == 32, "MeshClusterStreams must match the GPU ClusterStreams layout");

struct MeshPackedPage
{
    std::vector<uint32_t> positions;
    std::vector<uint32_t> attributes;
    std::vector<uint32_t> skin;
    std::vector<MeshClusterStreams> clusters;
    std::vector<uint32_t> cones;
};

struct MeshStats
{
    uint64_t disk_size = 0;
    uint32_t vertices = 0;
    uint32_t triangles = 0;
    uint32_t slots = 0;
    uint32_t clusters = 0;
    uint64_t cluster_vertices = 0;
    uint64_t cluster_triangles = 0;
    uint32_t lods = 0;
    uint32_t joints = 0;
    vec3 size = vec3(0.0f);
    vec3 bounds_min = vec3(0.0f);
};

const char* mesh_build(const MeshSource& p_src, MeshData& r_data);
const char* mesh_validate_tables(const MeshData& p_data);
const char* mesh_validate_page(const MeshData& p_tables, uint32_t p_page, const MeshPageData& p_data);
const char* mesh_validate(const MeshData& p_data);
const char* mesh_validate_sdf(const std::vector<uint32_t>& p_words);
std::vector<MeshJointBox> mesh_build_joint_boxes(const MeshData& p_data);
bool mesh_write(const std::filesystem::path& p_bin, Guid p_guid, const MeshData& p_data);
bool mesh_open(const std::filesystem::path& p_bin, MeshData& r_tables, uint32_t& r_version, std::string& r_error);
const char* mesh_decode_page(const uint8_t* p_blob, size_t p_size, const MeshPage& p_page, uint32_t p_flags, MeshPageData& r_out);
void mesh_page_slice(const MeshData& p_data, uint32_t p_page, MeshPageData& r_out);
void mesh_pack_page(const MeshData& p_tables, uint32_t p_page, const MeshPageData& p_data, MeshPackedPage& r_out);
bool mesh_load(const std::filesystem::path& p_bin, MeshData& r_data, std::string& r_error);

bool mesh_read_stats(const std::filesystem::path& p_bin, MeshStats& r_stats);
size_t mesh_rig_bytes(const MeshRigHeader& p_header);
bool mesh_parse_rig(const uint8_t* p_data, size_t p_size, MeshRig& r_rig);
bool mesh_read_rig(const std::filesystem::path& p_bin, MeshRig& r_rig);

enum class MeshCollisionWrite : uint8_t { OK, NO_SLOT, FAILED };
bool mesh_read_collision(const std::filesystem::path& p_bin, std::vector<uint8_t>& r_collision);
bool mesh_has_collision_slot(const std::filesystem::path& p_bin);
MeshCollisionWrite mesh_write_collision(const std::filesystem::path& p_src, const std::filesystem::path& p_dst, const std::vector<uint8_t>& p_collision);
bool mesh_read_section(const std::filesystem::path& p_bin, MeshSectionType p_type, std::vector<uint8_t>& r_bytes, Guid* r_guid = nullptr);
bool mesh_replace_section(const std::filesystem::path& p_bin, MeshSectionType p_type, const std::vector<uint8_t>& p_bytes);

bool mesh_read_materials(const std::filesystem::path& p_bin, std::vector<Guid>& r_materials, Guid* r_guid = nullptr);
bool mesh_write_materials(const std::filesystem::path& p_bin, const std::vector<Guid>& p_materials);
bool mesh_asset_materials(const std::filesystem::path& p_lmesh, Guid& r_guid, std::vector<Guid>& r_materials);
bool mesh_save_asset_materials(const std::filesystem::path& p_lmesh, const std::vector<Guid>& p_materials);


enum class CollisionType : uint8_t { MESH, HULL, BOX, SPHERE, CAPSULE, SHAPES, CYLINDER, TAPERED_CYLINDER, TAPERED_CAPSULE, WEDGE, NONE, COUNT };

bool collision_type_shape(CollisionType p_type);

const char* collision_type_name(CollisionType p_type);
const char* collision_type_label(CollisionType p_type);
CollisionType collision_type_from_name(const std::string& p_name, CollisionType p_fallback);

struct CollisionPayloadHeader
{
    uint32_t type;
    uint32_t vertex_count;
    uint32_t triangle_count;
    uint32_t source_triangle_count;
    vec4 bounds_min;
    vec4 bounds_max;
    vec4 center;
    vec4 rotation;
    vec4 half_extents;
};

static_assert(sizeof(CollisionPayloadHeader) == 96, "CollisionPayloadHeader layout changed");
static_assert(std::is_trivially_copyable_v<CollisionPayloadHeader>, "must be blittable");

struct CollisionShape
{
    uint32_t type = (uint32_t)CollisionType::BOX;
    float radius = 0.5f;
    float half_height = 0.5f;
    float top_radius = 0.25f;
    vec4 center = vec4(0.0f);
    vec4 rotation = vec4(0.0f, 0.0f, 0.0f, 1.0f);
    vec4 half_extents = vec4(0.5f, 0.5f, 0.5f, 0.0f);

    CollisionType kind() const { return (CollisionType)type; }
    quat orientation() const { return quat(rotation.w, rotation.x, rotation.y, rotation.z); }
};

static_assert(sizeof(CollisionShape) == 64, "CollisionShape layout changed");
static_assert(std::is_trivially_copyable_v<CollisionShape>, "must be blittable");

struct CollisionPart
{
    uint32_t type = (uint32_t)CollisionType::MESH;
    uint32_t vertex_first = 0;
    uint32_t vertex_count = 0;
    uint32_t index_first = 0;
    uint32_t index_count = 0;

    CollisionType kind() const { return (CollisionType)type; }
};

static_assert(sizeof(CollisionPart) == 20, "CollisionPart layout changed");
static_assert(std::is_trivially_copyable_v<CollisionPart>, "must be blittable");

struct Collision
{
    Guid guid;
    CollisionType type = CollisionType::MESH;
    std::vector<vec3> vertices;
    std::vector<uint32_t> indices;
    uint32_t source_triangles = 0;
    vec3 bounds_min = vec3(0.0f);
    vec3 bounds_max = vec3(0.0f);
    vec3 center = vec3(0.0f);
    quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
    vec3 half_extents = vec3(0.0f);
    float radius = 0.0f;
    float half_height = 0.0f;
    std::vector<CollisionShape> shapes;
    std::vector<CollisionPart> parts;

    uint32_t triangle_count() const { return (uint32_t)(indices.size() / 3); }
    bool has_triangle_mesh() const;
    bool primitive() const { return type == CollisionType::BOX || type == CollisionType::SPHERE || type == CollisionType::CAPSULE; }

    std::vector<uint8_t> to_payload() const;
    Error from_payload(const uint8_t* p_data, size_t p_size);
};


inline constexpr uint32_t SKELETON_MAX_JOINTS = 1024;
inline constexpr int32_t SKELETON_NO_JOINT = -1;

struct JointTransform
{
    vec3 translation = vec3(0.0f);
    quat rotation = quat(1.0f, 0.0f, 0.0f, 0.0f);
    vec3 scale = vec3(1.0f);

    mat4 matrix() const;
};

static_assert(sizeof(JointTransform) == 40, "JointTransform layout changed");
static_assert(std::is_trivially_copyable_v<JointTransform>, "must be blittable");

struct SkeletonPayloadHeader
{
    uint64_t fingerprint;
    uint32_t joint_count;
    uint32_t name_bytes;
};

static_assert(sizeof(SkeletonPayloadHeader) == 16, "SkeletonPayloadHeader layout changed");
static_assert(std::is_trivially_copyable_v<SkeletonPayloadHeader>, "must be blittable");

struct Skeleton
{
    Guid guid;
    std::vector<std::string> names;
    std::vector<int32_t> parents;
    std::vector<JointTransform> rest;

    uint32_t joint_count() const { return (uint32_t)names.size(); }
    int32_t find(std::string_view p_name) const;
    uint64_t fingerprint() const;
    void globals(const JointTransform* p_local, mat4* r_global) const;

    Error load_cooked(const std::filesystem::path& p_path);
    Error save_cooked(const std::filesystem::path& p_path) const;
    Error encode(std::vector<uint8_t>& r_payload) const;
    Error decode(const std::vector<uint8_t>& p_payload);
};

}
