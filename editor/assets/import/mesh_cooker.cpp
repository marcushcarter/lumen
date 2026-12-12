#include <editor/assets/import/mesh_cooker.h>
#include <editor/application/editor_context.h>
#include <editor/assets/import/asset_import_tracker.h>
#include <editor/assets/import/skeleton_cooker.h>
#include <editor/assets/import/proxy_cooker.h>
#include <core/io/file_io.h>
#include <core/assets/asset_common.h>
#include <core/assets/lmesh.h>
#include <core/project/project.h>
#include <core/base/jobs.h>
#include <drivers/toml/toml_helpers.h>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>
#include <assimp/matrix3x3.h>
#include <meshoptimizer.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <utils.h>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <utility>
#include <algorithm>
#include <cstring>
#include <cmath>
#include <cfloat>

namespace lumen {

using namespace glm;

struct MeshSource
{
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> tri_slots;
    uint32_t slot_count = 0;
    std::vector<uint32_t> vertex_slots;
    std::vector<SkinVertex> skin_vertices;
    std::vector<std::string> joints;
    std::vector<mat4> inverse_binds;
    std::vector<Cluster> clusters;
    std::vector<ClusterGroup> groups;
    vec3 pos_min, pos_extent;
    vec2 uv_min, uv_extent;
    vec4 bounds_sphere;
};

struct SrcVert { vec3 p; vec3 n; vec2 uv; };

static i16vec2 _oct_encode(vec3 n)
{
    const float s = abs(n.x) + abs(n.y) + abs(n.z);
    if (s > 0.0f) n /= s;
    vec2 e = vec2(n.x, n.y);
    if (n.z < 0.0f) e = (1.0f - abs(vec2(e.y, e.x))) * vec2(e.x >= 0.0f ? 1.0f : -1.0f, e.y >= 0.0f ? 1.0f : -1.0f);
    e = clamp(e, -1.0f, 1.0f);
    return i16vec2((int16_t)glm::round(e.x * 32767.0f), (int16_t)glm::round(e.y * 32767.0f));
}

static const SkinVertex SKIN_RIGID = { u8vec4(0), u8vec4(255, 0, 0, 0) };
static constexpr float SKIN_WEIGHT_TRIM = 0.05f;

static mat4 _to_glm(const aiMatrix4x4& m)
{
    return mat4(m.a1, m.b1, m.c1, m.d1, m.a2, m.b2, m.c2, m.d2, m.a3, m.b3, m.c3, m.d3, m.a4, m.b4, m.c4, m.d4);
}

void _gather_node(const aiScene* p_scene, const aiNode* p_node, const aiMatrix4x4& p_parent, const std::vector<uint32_t>& p_slot_of, std::vector<SrcVert>& r_verts, std::vector<uint32_t>& r_indices, std::vector<SkinVertex>& r_skin, std::vector<uint32_t>& r_vert_slots, MeshSource& r_src)
{
    const aiMatrix4x4 world = p_parent * p_node->mTransformation;

    const aiMatrix3x3 lin(world);
    const float det = lin.Determinant();
    aiMatrix3x3 nrm_mtx = lin;
    if (std::abs(det) > 1e-12f) nrm_mtx.Inverse().Transpose();
    const bool mirrored = det < 0.0f;

    for (uint32_t i = 0; i < p_node->mNumMeshes; i++) {
        const aiMesh* mesh = p_scene->mMeshes[p_node->mMeshes[i]];
        const uint32_t base = (uint32_t)r_verts.size();

        for (uint32_t vi = 0; vi < mesh->mNumVertices; vi++) {
            const aiVector3D p = world * mesh->mVertices[vi];
            const aiVector3D n = mesh->HasNormals() ? (nrm_mtx * mesh->mNormals[vi]) : aiVector3D(0.0f, 0.0f, 1.0f);
            SrcVert v{};
            v.p = vec3(p.x, p.y, p.z);
            v.n = vec3(n.x, n.y, n.z);
            v.uv = mesh->HasTextureCoords(0) ? vec2(mesh->mTextureCoords[0][vi].x, mesh->mTextureCoords[0][vi].y) : vec2(0.0f);
            r_verts.push_back(v);
        }
        const uint32_t slot = mesh->mMaterialIndex < p_slot_of.size() ? p_slot_of[mesh->mMaterialIndex] : 0u;
        r_vert_slots.resize(r_verts.size(), slot);

        const bool mesh_skinned = mesh->mNumBones > 0;
        if (mesh_skinned || !r_skin.empty()) r_skin.resize(r_verts.size(), SKIN_RIGID);

        if (mesh_skinned) {
            std::vector<vec4>  acc_w(mesh->mNumVertices, vec4(0.0f));
            std::vector<uvec4> acc_j(mesh->mNumVertices, uvec4(0u));
            std::vector<int>   cnt(mesh->mNumVertices, 0);

            for (uint32_t b = 0; b < mesh->mNumBones; b++) {
                const aiBone* bone = mesh->mBones[b];
                const std::string name = bone->mName.C_Str();
                const uint32_t joint = (uint32_t)(std::find(r_src.joints.begin(), r_src.joints.end(), name) - r_src.joints.begin());
                if (joint == r_src.joints.size()) {
                    r_src.joints.push_back(name);
                    r_src.inverse_binds.push_back(_to_glm(bone->mOffsetMatrix) * inverse(_to_glm(world)));
                }
                for (uint32_t w = 0; w < bone->mNumWeights; w++) {
                    const uint32_t vid = bone->mWeights[w].mVertexId;
                    const float weight = bone->mWeights[w].mWeight;
                    if (cnt[vid] < 4) {
                        const int s = cnt[vid]++;
                        acc_j[vid][s] = joint;
                        acc_w[vid][s] = weight;
                    } else {
                        int mn = 0; for (int k = 1; k < 4; k++) if (acc_w[vid][k] < acc_w[vid][mn]) mn = k;
                        if (weight > acc_w[vid][mn]) { acc_w[vid][mn] = weight; acc_j[vid][mn] = joint; }
                    }
                }
            }

            for (uint32_t vi = 0; vi < mesh->mNumVertices; vi++) {
                vec4 wv = acc_w[vi];
                float sum = wv.x + wv.y + wv.z + wv.w;
                wv = sum > 0.0f ? wv / sum : vec4(1.0f, 0.0f, 0.0f, 0.0f);
                for (int k = 0; k < 4; k++) {
                    if (wv[k] < SKIN_WEIGHT_TRIM) wv[k] = 0.0f;
                }
                sum = wv.x + wv.y + wv.z + wv.w;
                wv = sum > 0.0f ? wv / sum : vec4(1.0f, 0.0f, 0.0f, 0.0f);
                SkinVertex sv{};
                sv.joints = u8vec4((uint8_t)glm::min(acc_j[vi].x, 255u), (uint8_t)glm::min(acc_j[vi].y, 255u), (uint8_t)glm::min(acc_j[vi].z, 255u), (uint8_t)glm::min(acc_j[vi].w, 255u));
                int q[4], q_sum = 0, q_max = 0;
                for (int k = 0; k < 4; k++) { q[k] = (int)glm::round(wv[k] * 255.0f); q_sum += q[k]; if (q[k] > q[q_max]) q_max = k; }
                q[q_max] += 255 - q_sum;
                sv.weights = u8vec4((uint8_t)q[0], (uint8_t)q[1], (uint8_t)q[2], (uint8_t)q[3]);
                r_skin[base + vi] = sv;
            }
        }

        for (uint32_t fi = 0; fi < mesh->mNumFaces; fi++) {
            const aiFace& face = mesh->mFaces[fi];
            if (face.mNumIndices != 3) continue;
            r_indices.push_back(base + face.mIndices[0]);
            r_indices.push_back(base + face.mIndices[mirrored ? 2 : 1]);
            r_indices.push_back(base + face.mIndices[mirrored ? 1 : 2]);
        }
    }

    for (uint32_t c = 0; c < p_node->mNumChildren; c++)
        _gather_node(p_scene, p_node->mChildren[c], world, p_slot_of, r_verts, r_indices, r_skin, r_vert_slots, r_src);
}

static bool _near(const mat4& p_a, const mat4& p_b, float p_eps)
{
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            if (std::abs(p_a[c][r] - p_b[c][r]) > p_eps) return false;
        }
    }
    return true;
}

static void _fix_bind_space(const aiScene* p_scene, MeshSource& r_src)
{
    if (r_src.joints.empty()) return;
    std::vector<mat4> rest(r_src.joints.size());
    for (size_t j = 0; j < r_src.joints.size(); j++) {
        const aiNode* node = p_scene->mRootNode->FindNode(r_src.joints[j].c_str());
        if (!node) return;
        mat4 m(1.0f);
        for (const aiNode* n = node; n; n = n->mParent) m = _to_glm(n->mTransformation) * m;
        rest[j] = m * r_src.inverse_binds[j];
    }
    const mat4 offset = rest[0];
    const float eps = 1e-3f * std::max(1.0f, length(vec3(offset[3])));
    if (_near(offset, mat4(1.0f), eps)) return;
    for (const mat4& m : rest) {
        if (!_near(m, offset, eps)) return;
    }
    const mat4 fix = inverse(offset);
    for (mat4& b : r_src.inverse_binds) b = b * fix;
    log_write("MeshCooker: bind pose was in a different space than the skeleton, rebased onto the rest pose.");
}

bool _gather_scene(const aiScene* p_scene, std::vector<SrcVert>& r_verts, std::vector<uint32_t>& r_indices, std::vector<SkinVertex>& r_skin, MeshSource& r_src)
{
    const std::vector<uint32_t> slots = MeshCooker::material_slots(p_scene);
    std::vector<uint32_t> slot_of(p_scene->mNumMaterials, 0u);
    for (uint32_t s = 0; s < (uint32_t)slots.size(); ++s) slot_of[slots[s]] = s;
    r_src.slot_count = std::max(1u, (uint32_t)slots.size());

    _gather_node(p_scene, p_scene->mRootNode, aiMatrix4x4(), slot_of, r_verts, r_indices, r_skin, r_src.vertex_slots, r_src);
    if (r_src.joints.size() > MESH_MAX_JOINTS) {
        log_write("MeshCooker: %zu bones is over the limit of %u, importing without skinning.", r_src.joints.size(), MESH_MAX_JOINTS);
        r_skin.clear();
    }
    if (!r_skin.empty()) {
        r_skin.resize(r_verts.size(), SKIN_RIGID);
        _fix_bind_space(p_scene, r_src);
    }
    return !r_verts.empty() && !r_indices.empty();
}

void _pack_vertices(std::vector<SrcVert>& r_verts, MeshSource& r_src)
{
    vec3 pmin = r_verts[0].p, pmax = r_verts[0].p;
    vec2 uvmin = r_verts[0].uv, uvmax = r_verts[0].uv;
    for (const SrcVert& v : r_verts) {
        pmin = glm::min(pmin, v.p); pmax = glm::max(pmax, v.p);
        uvmin = glm::min(uvmin, v.uv); uvmax = glm::max(uvmax, v.uv);
    }
    const vec3 pextent = pmax - pmin;
    const vec2 uvextent = uvmax - uvmin;
    const vec3 inv_pext = vec3(pextent.x > 0.0f ? 1.0f / pextent.x : 0.0f, pextent.y > 0.0f ? 1.0f / pextent.y : 0.0f, pextent.z > 0.0f ? 1.0f / pextent.z : 0.0f);
    const vec2 inv_uvext = vec2(uvextent.x > 0.0f ? 1.0f / uvextent.x : 0.0f, uvextent.y > 0.0f ? 1.0f / uvextent.y : 0.0f);

    r_src.vertices.reserve(r_verts.size());
    for (SrcVert& v : r_verts) {
        const vec3 np = clamp((v.p - pmin) * inv_pext, 0.0f, 1.0f);
        const vec2 nu = clamp((v.uv - uvmin) * inv_uvext, 0.0f, 1.0f);
        const float nl = length(v.n);
        const vec3 nrm = nl > 1e-6f ? v.n / nl : vec3(0.0f, 0.0f, 1.0f);
        Vertex out{};
        out.position = u16vec3((uint16_t)glm::round(np.x * 65535.0f), (uint16_t)glm::round(np.y * 65535.0f), (uint16_t)glm::round(np.z * 65535.0f));
        out.normal = _oct_encode(nrm);
        out.uv = u16vec2((uint16_t)glm::round(nu.x * 65535.0f), (uint16_t)glm::round(nu.y * 65535.0f));
        r_src.vertices.push_back(out);

        v.p = pmin + (vec3(out.position) / 65535.0f) * pextent;
    }

    r_src.pos_min = pmin;
    r_src.pos_extent = pextent;
    r_src.uv_min = uvmin;
    r_src.uv_extent = uvextent;
    r_src.bounds_sphere = vec4((pmin + pmax) * 0.5f, length(pextent) * 0.5f);
}

std::pair<uint32_t, uint32_t> _build_meshlets(const std::vector<SrcVert>& p_verts, const std::vector<uint32_t>& p_idx, uint32_t p_self_group, const MeshCooker::CookSettings& p_settings, std::vector<uint32_t>& r_flat, MeshSource& r_src)
{
    const float cone_weight = 0.0f;
    const uint32_t max_tris = std::min(p_settings.max_tris, 256u);

    const size_t max_meshlets = meshopt_buildMeshletsBound(p_idx.size(), p_settings.max_verts, max_tris);
    std::vector<meshopt_Meshlet> meshlets(max_meshlets);
    std::vector<unsigned int> mv(max_meshlets * p_settings.max_verts);
    std::vector<unsigned char> mt(max_meshlets * max_tris * 3);

    const size_t count = meshopt_buildMeshlets(meshlets.data(), mv.data(), mt.data(), p_idx.data(), p_idx.size(), &p_verts[0].p.x, p_verts.size(), sizeof(SrcVert), p_settings.max_verts, max_tris, cone_weight);

    const uint32_t begin = (uint32_t)r_src.clusters.size();
    for (size_t mi = 0; mi < count; mi++) {
        const meshopt_Meshlet& ml = meshlets[mi];
        meshopt_optimizeMeshlet(&mv[ml.vertex_offset], &mt[ml.triangle_offset], ml.triangle_count, ml.vertex_count);

        const meshopt_Bounds b = meshopt_computeMeshletBounds(&mv[ml.vertex_offset], &mt[ml.triangle_offset], ml.triangle_count, &p_verts[0].p.x, p_verts.size(), sizeof(SrcVert));

        const uint32_t index_base = (uint32_t)r_flat.size();
        for (uint32_t t = 0; t < ml.triangle_count; t++) for (uint32_t k = 0; k < 3; k++) {
            r_flat.push_back(mv[ml.vertex_offset + mt[ml.triangle_offset + t * 3u + k]]);
        }
        const uint32_t index_count = ml.triangle_count * 3u;

        const vec4 cull_sphere = vec4(b.center[0], b.center[1], b.center[2], b.radius);
        r_src.clusters.push_back(Cluster{ index_base, index_count, cull_sphere, p_self_group, CLUSTER_GROUP_NONE });
    }
    return { begin, (uint32_t)r_src.clusters.size() };
}

void _finalize(MeshSource& r_src)
{
    const uint32_t tri_count = (uint32_t)r_src.indices.size() / 3;
    r_src.tri_slots.resize(tri_count);
    uint32_t mixed = 0;
    for (uint32_t t = 0; t < tri_count; ++t) {
        const uint32_t s0 = r_src.vertex_slots[r_src.indices[t * 3u + 0u]];
        const uint32_t s1 = r_src.vertex_slots[r_src.indices[t * 3u + 1u]];
        const uint32_t s2 = r_src.vertex_slots[r_src.indices[t * 3u + 2u]];
        if (s0 != s1 || s0 != s2) ++mixed;
        r_src.tri_slots[t] = s0;
    }
    if (mixed) log_write("MeshCooker: %u triangles span more than one material slot.", mixed);
    if (r_src.slot_count == 0) r_src.slot_count = 1;
}

static void _apply_import_transform(const MeshCooker::CookSettings& p_settings, std::vector<SrcVert>& r_verts, std::vector<SkinVertex>& r_skin, MeshSource& r_src)
{
    if (!p_settings.load_skeleton) r_skin.clear();
    if (r_skin.empty()) {
        r_src.joints.clear();
        r_src.inverse_binds.clear();
    }
    const mat4 import = MeshCooker::import_matrix(p_settings);
    const mat4 import_inv = inverse(import);
    for (mat4& b : r_src.inverse_binds) b = b * import_inv;
    const bool rotate = p_settings.rotation != vec3(0.0f);
    const mat3 rot = mat3_cast(quat(radians(p_settings.rotation)));
    for (SrcVert& v : r_verts) {
        v.p *= p_settings.scale;
        if (rotate) {
            v.p = rot * v.p;
            v.n = rot * v.n;
        }
        v.p += p_settings.translation;
    }
}

bool _load_single_cluster(const aiScene* p_scene, const MeshCooker::CookSettings& p_settings, const ImportStep& p_step, MeshSource& r_src)
{
    std::vector<SrcVert> verts; std::vector<uint32_t> indices; std::vector<SkinVertex> skin;
    if (!_gather_scene(p_scene, verts, indices, skin, r_src)) return false;

    _apply_import_transform(p_settings, verts, skin, r_src);

    _pack_vertices(verts, r_src);
    p_step.report(MeshCooker::GATHER_SHARE);
    r_src.indices = std::move(indices);
    if (!skin.empty()) r_src.skin_vertices = std::move(skin);

    const vec4 sphere = r_src.bounds_sphere;
    r_src.clusters.push_back(Cluster{ 0u, (uint32_t)r_src.indices.size(), sphere, CLUSTER_GROUP_NONE, CLUSTER_GROUP_NONE });

    _finalize(r_src);
    return true;
}

bool _load_clustered(const aiScene* p_scene, const MeshCooker::CookSettings& p_settings, const ImportStep& p_step, MeshSource& r_src)
{
    std::vector<SrcVert> verts; std::vector<uint32_t> indices; std::vector<SkinVertex> skin;
    if (!_gather_scene(p_scene, verts, indices, skin, r_src)) return false;

    _apply_import_transform(p_settings, verts, skin, r_src);

    _pack_vertices(verts, r_src);
    p_step.report(MeshCooker::GATHER_SHARE);
    if (!skin.empty()) r_src.skin_vertices = std::move(skin);

    meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), verts.size());

    std::vector<uint32_t> flat;
    flat.reserve(indices.size());
    const std::pair<uint32_t, uint32_t> built = _build_meshlets(verts, indices, CLUSTER_GROUP_NONE, p_settings, flat, r_src);
    if (built.first == built.second) return false;

    r_src.indices = std::move(flat);
    _finalize(r_src);
    return true;
}

static constexpr float DAG_LEVEL0_SHARE = 0.15f;
static constexpr float SIMPLIFY_NORMAL_WEIGHT = 0.5f;
static constexpr float SIMPLIFY_UV_WEIGHT = 0.25f;
static constexpr float SIMPLIFY_ATTRIBUTE_WEIGHTS[] = { SIMPLIFY_NORMAL_WEIGHT, SIMPLIFY_NORMAL_WEIGHT, SIMPLIFY_NORMAL_WEIGHT, SIMPLIFY_UV_WEIGHT, SIMPLIFY_UV_WEIGHT };
static constexpr size_t SIMPLIFY_ATTRIBUTE_COUNT = std::size(SIMPLIFY_ATTRIBUTE_WEIGHTS);
static_assert(offsetof(SrcVert, uv) == offsetof(SrcVert, n) + sizeof(vec3), "normal and uv must be contiguous floats");

bool _load_clustered_dag(const aiScene* p_scene, const MeshCooker::CookSettings& p_settings, const ImportStep& p_step, MeshSource& r_src)
{
    std::vector<SrcVert> verts; std::vector<uint32_t> indices; std::vector<SkinVertex> skin;
    if (!_gather_scene(p_scene, verts, indices, skin, r_src)) return false;

    _apply_import_transform(p_settings, verts, skin, r_src);

    _pack_vertices(verts, r_src);
    p_step.report(MeshCooker::GATHER_SHARE);
    if (!skin.empty()) r_src.skin_vertices = std::move(skin);

    meshopt_optimizeVertexCache(indices.data(), indices.data(), indices.size(), verts.size());

    std::vector<uint32_t> remap(verts.size());
    meshopt_generatePositionRemap(remap.data(), &verts[0].p.x, verts.size(), sizeof(SrcVert));

    std::vector<uint32_t> flat;
    flat.reserve(indices.size() * 2);

    std::pair<uint32_t, uint32_t> lvl0 = _build_meshlets(verts, indices, CLUSTER_GROUP_NONE, p_settings, flat, r_src);
    std::vector<uint32_t> cur;
    for (uint32_t c = lvl0.first; c < lvl0.second; c++) cur.push_back(c);

    const ImportStep dag_step = p_step.sub(MeshCooker::GATHER_SHARE, MeshCooker::BUILD_END);
    const float lod0_clusters = (float)std::max<size_t>(cur.size(), 1);
    dag_step.report(DAG_LEVEL0_SHARE);

    for (uint32_t L = 1; L < p_settings.max_levels && cur.size() > 1; L++) {
        const size_t cluster_count = cur.size();

        std::vector<uint32_t> part_idx;
        std::vector<uint32_t> part_counts(cluster_count);
        for (size_t i = 0; i < cluster_count; i++) {
            const Cluster& cl = r_src.clusters[cur[i]];
            part_counts[i] = cl.index_count;
            part_idx.insert(part_idx.end(), flat.begin() + cl.index_base, flat.begin() + cl.index_base + cl.index_count);
        }

        std::vector<uint32_t> part(cluster_count);
        const size_t group_count = meshopt_partitionClusters(part.data(), part_idx.data(), part_idx.size(), part_counts.data(), cluster_count, &verts[0].p.x, verts.size(), sizeof(SrcVert), p_settings.group_size);
        if (group_count == 0) break;

        std::vector<int> owner(verts.size(), -1);
        std::vector<unsigned char> lock(verts.size(), 0);
        for (size_t i = 0; i < cluster_count; i++) {
            const Cluster& cl = r_src.clusters[cur[i]];
            const int g = (int)part[i];
            for (uint32_t k = 0; k < cl.index_count; k++) {
                const uint32_t v = remap[flat[cl.index_base + k]];
                if (owner[v] == -1) owner[v] = g;
                else if (owner[v] != g) lock[v] = 1;
            }
        }
        for (size_t v = 0; v < verts.size(); v++) lock[v] = lock[remap[v]];

        std::vector<uint32_t> next;
        bool any_progress = false;

        const float level_from = 1.0f - (float)cluster_count / lod0_clusters;
        const float level_to = 1.0f - (float)cluster_count * 0.5f / lod0_clusters;
        for (size_t g = 0; g < group_count; g++) {
            if (p_step.cancelled()) return false;
            dag_step.report(DAG_LEVEL0_SHARE + (1.0f - DAG_LEVEL0_SHARE) * (level_from + (level_to - level_from) * (float)g / (float)group_count));
            std::vector<uint32_t> members;
            std::vector<uint32_t> gidx;
            std::vector<vec4> child_spheres;
            float child_err = 0.0f;

            for (size_t i = 0; i < cluster_count; i++) {
                if (part[i] != g) continue;
                const uint32_t ci = cur[i];
                const Cluster& cl = r_src.clusters[ci];
                members.push_back(ci);
                gidx.insert(gidx.end(), flat.begin() + cl.index_base, flat.begin() + cl.index_base + cl.index_count);
                const vec4 ss = (cl.self_group == CLUSTER_GROUP_NONE) ? cl.cull_sphere : r_src.groups[cl.self_group].sphere;
                const float se = (cl.self_group == CLUSTER_GROUP_NONE) ? 0.0f : r_src.groups[cl.self_group].error;
                child_spheres.push_back(ss);
                child_err = glm::max(child_err, se);
            }
            if (members.empty()) continue;

            const size_t target = ((gidx.size() / 3) / 2) * 3;
            std::vector<uint32_t> simp(gidx.size());
            float simp_err = 0.0f;
            size_t n = 0;
            if (target >= 3)
                n = meshopt_simplifyWithAttributes(simp.data(), gidx.data(), gidx.size(), &verts[0].p.x, verts.size(), sizeof(SrcVert), &verts[0].n.x, sizeof(SrcVert), SIMPLIFY_ATTRIBUTE_WEIGHTS, SIMPLIFY_ATTRIBUTE_COUNT, lock.data(), target, FLT_MAX, meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute, &simp_err);

            if (n < 3 || n >= gidx.size()) {
                for (uint32_t ci : members) next.push_back(ci);
                continue;
            }
            simp.resize(n);

            const meshopt_Bounds gb = meshopt_computeSphereBounds(&child_spheres[0].x, child_spheres.size(), sizeof(vec4), &child_spheres[0].w, sizeof(vec4));
            const uint32_t gid = (uint32_t)r_src.groups.size();
            r_src.groups.push_back(ClusterGroup{ vec4(gb.center[0], gb.center[1], gb.center[2], gb.radius), child_err + simp_err, L });

            for (uint32_t ci : members) r_src.clusters[ci].parent_group = gid;

            std::pair<uint32_t, uint32_t> ng = _build_meshlets(verts, simp, gid, p_settings, flat, r_src);
            for (uint32_t c = ng.first; c < ng.second; c++) next.push_back(c);
            any_progress = true;
        }

        if (!any_progress) break;
        cur = std::move(next);
    }

    r_src.indices = std::move(flat);
    _finalize(r_src);
    return true;
}

static void _collect_slots(const aiScene* p_scene, const aiNode* p_node, std::vector<uint32_t>& r_used)
{
    for (uint32_t i = 0; i < p_node->mNumMeshes; i++) {
        const aiMesh* mesh = p_scene->mMeshes[p_node->mMeshes[i]];
        if ((mesh->mPrimitiveTypes & aiPrimitiveType_TRIANGLE) && mesh->mMaterialIndex < p_scene->mNumMaterials) r_used.push_back(mesh->mMaterialIndex);
    }
    for (uint32_t c = 0; c < p_node->mNumChildren; c++) _collect_slots(p_scene, p_node->mChildren[c], r_used);
}

std::vector<uint32_t> MeshCooker::material_slots(const aiScene* p_scene)
{
    std::vector<uint32_t> used;
    if (!p_scene || !p_scene->mRootNode) return used;
    _collect_slots(p_scene, p_scene->mRootNode, used);
    std::sort(used.begin(), used.end());
    used.erase(std::unique(used.begin(), used.end()), used.end());
    return used;
}

unsigned MeshCooker::import_flags() { return aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_GenSmoothNormals | aiProcess_GenUVCoords | aiProcess_LimitBoneWeights | aiProcess_ImproveCacheLocality | aiProcess_FlipUVs; }

mat4 MeshCooker::import_matrix(const CookSettings& p_settings)
{
    return translate(mat4(1.0f), p_settings.translation) * mat4_cast(quat(radians(p_settings.rotation))) * glm::scale(mat4(1.0f), vec3(p_settings.scale));
}

static vec3 _read_vec3(const toml::node_view<toml::node>& p_node, const vec3& p_fallback)
{
    const toml::array* arr = p_node.as_array();
    if (!arr || arr->size() != 3) return p_fallback;
    vec3 v = p_fallback;
    for (size_t i = 0; i < 3; i++) v[(int)i] = (float)(*arr)[i].value_or((double)p_fallback[(int)i]);
    return v;
}

bool MeshCooker::load_settings(const std::filesystem::path& p_lmesh, CookSettings& r_settings, std::filesystem::path& r_source)
{
    toml::table tbl;
    try { tbl = toml::parse_file(p_lmesh.string()); }
    catch (const toml::parse_error&) { return false; }
    const toml::node_view<toml::node> rec = tbl["import"];
    const std::string source = rec["source"].value_or(std::string());
    if (source.empty()) return false;

    r_source = std::filesystem::path(source);
    r_settings.translation = _read_vec3(rec["translation"], r_settings.translation);
    r_settings.rotation = _read_vec3(rec["rotation"], r_settings.rotation);
    r_settings.scale = (float)rec["scale"].value_or((double)r_settings.scale);
    r_settings.load_skeleton = rec["load_skeleton"].value_or(r_settings.load_skeleton);
    r_settings.generate_materials = rec["generate_materials"].value_or(r_settings.generate_materials);
    if (const toml::table* import = rec.as_table()) collision_settings_read(*import, r_settings.collision);
    r_settings.dag_level = mesh_dag_level_from_name(rec["dag_level"].value_or(std::string()), r_settings.dag_level);
    r_settings.max_verts = (uint32_t)rec["max_verts"].value_or((int64_t)r_settings.max_verts);
    r_settings.max_tris = (uint32_t)rec["max_tris"].value_or((int64_t)r_settings.max_tris);
    r_settings.group_size = (uint32_t)rec["group_size"].value_or((int64_t)r_settings.group_size);
    r_settings.max_levels = (uint32_t)rec["max_levels"].value_or((int64_t)r_settings.max_levels);
    return true;
}

Error MeshCooker::cook_scene(const Job& p_job, const aiScene* p_scene)
{
    using enum Error;

    const ImportStep& step = p_job.step;
    const aiScene* scene = p_scene;
    if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode || scene->mNumMeshes == 0) {
        log_write("MeshCooker: no usable scene in %s", p_job.source.string().c_str());
        return FAILED;
    }

    MeshSource src;
    bool ok = false;
    switch (p_job.settings.dag_level) {
        case MeshDagLevel::FLAT: ok = _load_single_cluster(scene, p_job.settings, step, src); break;
        case MeshDagLevel::CLUSTERED: ok = _load_clustered(scene, p_job.settings, step, src); break;
        case MeshDagLevel::CLUSTERED_DAG: ok = _load_clustered_dag(scene, p_job.settings, step, src); break;
    }
    if (step.cancelled()) return CANCELED;
    if (!ok) { log_write("MeshCooker: %s produced no geometry", p_job.source.string().c_str()); return FAILED; }

    step.report(BUILD_END);

    const bool skinned = !src.skin_vertices.empty();

    std::vector<uint32_t> proxy;
    {
        ProxyCooker::Source ps;
        ps.positions.resize(src.vertices.size());
        ps.normals.resize(src.vertices.size());
        ps.vertex_slots.resize(src.vertices.size(), 0u);
        for (size_t i = 0; i < src.vertices.size(); i++) {
            ps.positions[i] = src.pos_min + (vec3(src.vertices[i].position) / 65535.0f) * src.pos_extent;
            ps.normals[i] = src.vertices[i].normal;
            if (i < src.vertex_slots.size()) ps.vertex_slots[i] = src.vertex_slots[i];
        }
        for (const Cluster& c : src.clusters) {
            if (c.self_group != CLUSTER_GROUP_NONE) continue;
            ps.indices.insert(ps.indices.end(), src.indices.begin() + c.index_base, src.indices.begin() + c.index_base + c.index_count);
        }
        ps.radius = src.bounds_sphere.w;
        if (src.skin_vertices.size() == src.vertices.size()) ps.skin = src.skin_vertices;
        ProxyCooker::Stats stats;
        const ImportStep proxy_step = step.sub(BUILD_END, PROXY_END);
        proxy = ProxyCooker::cook(ps, &proxy_step, stats);
        if (step.cancelled()) return CANCELED;
        if (proxy.empty()) log_write("MeshCooker: %s: no proxy (source tris=%u)", p_job.source.string().c_str(), stats.source_tris);
        else log_write("MeshCooker: %s: proxy tris=%u/%u lod=%u verts=%u nodes=%u depth=%u interior=%u error=%.4f", p_job.source.string().c_str(), stats.tris, stats.source_tris, stats.lod_tris, stats.vertices, stats.nodes, stats.depth, stats.interior, stats.error);
        if (!proxy.empty()) {
            if (stats.sdf_words) log_write("MeshCooker: %s: sdf voxel=%.3f dims=%ux%ux%u words=%u remesh tris=%u", p_job.source.string().c_str(), stats.sdf_voxel, stats.sdf_dims.x, stats.sdf_dims.y, stats.sdf_dims.z, stats.sdf_words, stats.remesh_tris);
            else if (!skinned) log_write("MeshCooker: %s: no sdf", p_job.source.string().c_str());
        }
    }

    LMeshSource out;
    out.positions.resize(src.vertices.size());
    out.attributes.resize(src.vertices.size());
    for (size_t i = 0; i < src.vertices.size(); i++) {
        out.positions[i] = { src.vertices[i].position, 0 };
        out.attributes[i] = { src.vertices[i].normal, src.vertices[i].uv };
    }
    out.skin = std::move(src.skin_vertices);
    out.indices = std::move(src.indices);
    out.tri_slots = std::move(src.tri_slots);
    out.clusters = std::move(src.clusters);
    out.groups = std::move(src.groups);
    out.slot_count = src.slot_count;
    out.pos_min = src.pos_min;
    out.pos_extent = src.pos_extent;
    out.uv_min = src.uv_min;
    out.uv_extent = src.uv_extent;
    out.bounds_sphere = src.bounds_sphere;
    if (skinned) {
        out.rig.skeleton = p_job.guid;
        out.rig.joints = src.joints;
        out.rig.inverse_binds = src.inverse_binds;
    }

    LMeshData data;
    if (const char* why = lmesh_build(out, data)) {
        log_write("MeshCooker: %s: %s", p_job.source.string().c_str(), why);
        return FAILED;
    }
    data.collision = p_job.collision;
    data.proxy = std::move(proxy);
    if (skinned && p_job.skeleton_data) {
        LSkeleton skeleton = *p_job.skeleton_data;
        skeleton.guid = p_job.guid;
        if (skeleton.encode(data.skeleton) != OK) {
            log_write("MeshCooker: %s: skeleton too large", p_job.source.string().c_str());
            return FAILED;
        }
    }
    if (!lmesh_write(p_job.content_bin, p_job.guid, data)) {
        log_write("MeshCooker: couldn't write '%s'", p_job.content_bin.string().c_str());
        return FAILED;
    }

    toml::table tbl {
        { "asset", toml::table{
            { "version", static_cast<int64_t>(LASSET_VERSION) },
            { "guid", p_job.guid.to_string() },
            { "type", static_cast<int64_t>(AssetType::MESH) } }},
        { "import", toml::table{
            { "source", p_job.source.generic_string() },
            { "translation", toml::array{ p_job.settings.translation.x, p_job.settings.translation.y, p_job.settings.translation.z } },
            { "rotation", toml::array{ p_job.settings.rotation.x, p_job.settings.rotation.y, p_job.settings.rotation.z } },
            { "scale", static_cast<double>(p_job.settings.scale) },
            { "load_skeleton", p_job.settings.load_skeleton },
            { "generate_materials", p_job.settings.generate_materials },
            { "dag_level", mesh_dag_level_name(p_job.settings.dag_level) },
            { "max_verts", static_cast<int64_t>(p_job.settings.max_verts) },
            { "max_tris", static_cast<int64_t>(p_job.settings.max_tris) },
            { "group_size", static_cast<int64_t>(p_job.settings.group_size) },
            { "max_levels", static_cast<int64_t>(p_job.settings.max_levels) } }},
        { std::string(asset_type_section(AssetType::MESH)), toml::table{
            { "skinned", skinned } }},
    };
    collision_settings_write(*tbl["import"].as_table(), p_job.settings.collision);
    if (!p_job.collision.empty()) tbl[asset_type_section(AssetType::MESH)].as_table()->insert_or_assign("collision", true);
    toml::array slots;
    for (Guid m : p_job.materials) slots.push_back(m.valid() ? m.to_string() : std::string{});
    tbl[asset_type_section(AssetType::MESH)].as_table()->insert_or_assign("materials", std::move(slots));
    std::string text; { std::ostringstream ss; ss << tbl; text = ss.str(); }
    if (!write_file_atomic(p_job.dst_lmesh, text.data(), text.size())) return FAILED;

    step.report(1.0f);
    return OK;
}

}
