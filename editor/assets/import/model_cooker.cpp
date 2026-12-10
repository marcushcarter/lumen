#include <editor/assets/import/model_cooker.h>
#include <editor/assets/import/clip_analyzer.h>
#include <editor/application/editor_context.h>
#include <editor/assets/import/animation_cooker.h>
#include <editor/assets/import/skeleton_cooker.h>
#include <editor/assets/import/collision_cooker.h>
#include <core/assets/asset_common.h>
#include <core/assets/lmesh.h>
#include <core/assets/lmaterial.h>
#include <core/project/project.h>
#include <core/base/jobs.h>
#include <core/base/error.h>
#include <assimp/config.h>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/material.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <toml++/toml.hpp>
#include <vector>

namespace lumen {

struct MapRef { std::filesystem::path source; TextureUsage usage = TextureUsage::COLOR; float alpha_cutoff = 0.0f; };
struct SlotMaps { MapRef base; MapRef normal; };

static std::filesystem::path _texture_path(const std::filesystem::path& p_source_dir, const aiString& p_ref)
{
    std::filesystem::path p(std::u8string_view(reinterpret_cast<const char8_t*>(p_ref.C_Str()), p_ref.length));
    if (p.is_relative()) p = p_source_dir / p;
    p = p.lexically_normal();
    std::error_code ec;
    if (std::filesystem::exists(p, ec)) return p;
    const std::filesystem::path flat = p_source_dir / p.filename();
    return std::filesystem::exists(flat, ec) ? flat : std::filesystem::path{};
}

void ModelCooker::fbx_to_meters(const aiScene* p_scene)
{
    float unit_cm = 0.0f;
    if (!p_scene->mMetaData || !p_scene->mMetaData->Get("UnitScaleFactor", unit_cm) || unit_cm <= 0.0f) return;
    aiMatrix4x4 to_meters;
    aiMatrix4x4::Scaling(aiVector3D(unit_cm * 0.01f), to_meters);
    p_scene->mRootNode->mTransformation = to_meters * p_scene->mRootNode->mTransformation;
}

static AlphaMode _alpha_mode(const aiMaterial* p_mat)
{
    aiString mode;
    if (p_mat->Get("$mat.gltf.alphaMode", 0, 0, mode) != AI_SUCCESS) return AlphaMode::NONE;
    if (std::strcmp(mode.C_Str(), "MASK") == 0) return AlphaMode::MASKED;
    if (std::strcmp(mode.C_Str(), "BLEND") == 0) return AlphaMode::BLEND;
    return AlphaMode::NONE;
}

static float _alpha_cutoff(const aiMaterial* p_mat)
{
    float f = 0.5f;
    p_mat->Get("$mat.gltf.alphaCutoff", 0, 0, f);
    return f;
}

static MapRef _find_map(const aiMaterial* p_mat, std::initializer_list<aiTextureType> p_types, TextureUsage p_usage, const std::filesystem::path& p_source_dir, const std::filesystem::path& p_model)
{
    for (aiTextureType type : p_types) {
        if (p_mat->GetTextureCount(type) == 0) continue;
        aiString ref;
        if (p_mat->GetTexture(type, 0, &ref) != AI_SUCCESS || ref.length == 0) continue;
        if (ref.C_Str()[0] == '*') {
            log_write("ModelCooker: embedded textures in %s are not supported yet.", p_model.string().c_str());
            continue;
        }
        const std::filesystem::path path = _texture_path(p_source_dir, ref);
        if (path.empty()) {
            log_write("ModelCooker: texture '%s' not found.", ref.C_Str());
            continue;
        }
        return { path, p_usage };
    }
    return {};
}

static SlotMaps _resolve_maps(const aiMaterial* p_mat, const std::filesystem::path& p_source_dir, const std::filesystem::path& p_model)
{
    SlotMaps maps;
    maps.base = _find_map(p_mat, { aiTextureType_BASE_COLOR, aiTextureType_DIFFUSE }, TextureUsage::COLOR, p_source_dir, p_model);
    if (!maps.base.source.empty() && _alpha_mode(p_mat) == AlphaMode::MASKED) maps.base.alpha_cutoff = _alpha_cutoff(p_mat);
    maps.normal = _find_map(p_mat, { aiTextureType_NORMALS, aiTextureType_NORMAL_CAMERA }, TextureUsage::NORMAL, p_source_dir, p_model);
    return maps;
}

static bool _same_texture(const TextureCooker::Job& p_job, const MapRef& p_ref)
{
    return p_job.source == p_ref.source;
}

static std::vector<TextureCooker::Job> _texture_jobs(const ModelCooker::Job& p_job, const std::vector<SlotMaps>& p_maps, std::vector<std::filesystem::path>& r_finals)
{
    std::vector<TextureCooker::Job> jobs;
    std::vector<std::filesystem::path> used;
    const std::filesystem::path& dir = p_job.dst_dir;

    std::vector<MapRef> refs;
    for (const SlotMaps& m : p_maps) {
        refs.push_back(m.base);
        refs.push_back(m.normal);
    }
    for (const MapRef& r : refs) {
        if (r.source.empty()) continue;
        bool seen = false;
        for (const TextureCooker::Job& j : jobs) seen = seen || _same_texture(j, r);
        if (seen) continue;

        const std::wstring base = r.source.stem().wstring();
        std::filesystem::path dst = dir / (base + L".ltexture");
        for (uint32_t i = 1; std::find(used.begin(), used.end(), dst) != used.end(); ++i) dst = dir / (base + L"_" + std::to_wstring(i) + L".ltexture");
        used.push_back(dst);

        TextureCooker::Job tex;
        tex.source = r.source;
        tex.dst_ltexture = dst;
        std::filesystem::path saved_source;
        std::error_code exists_ec;
        if (!std::filesystem::exists(dst, exists_ec) || !TextureCooker::load_settings(dst, tex.settings, saved_source)) {
            tex.settings = p_job.settings.texture_settings;
            tex.settings.usage = r.usage;
            tex.settings.source_channel = -1;
            tex.settings.alpha_cutoff = r.alpha_cutoff;
        }
        std::filesystem::path content_bin;
        if (AssetImportTracker::resolve_import(*p_job.project, AssetType::TEXTURE, dst, tex.guid, content_bin) != Error::OK) {
            log_write("ModelCooker: '%s' exists and is not a texture.", dst.string().c_str());
            continue;
        }
        const ImportSession::Staged staged = p_job.session->stage(*p_job.project, dst, tex.guid, true, false);
        tex.dst_ltexture = staged.asset;
        tex.content_bin = staged.content_bin;
        jobs.push_back(std::move(tex));
        r_finals.push_back(dst);
    }
    return jobs;
}

static Guid _texture_guid(const std::vector<TextureCooker::Job>& p_jobs, const MapRef& p_ref)
{
    if (p_ref.source.empty()) return {};
    for (const TextureCooker::Job& j : p_jobs) {
        if (_same_texture(j, p_ref)) return j.guid;
    }
    return {};
}

static std::string _file_safe(std::string p_name)
{
    for (char& c : p_name) {
        if ((unsigned char)c < 32 || std::strchr("<>:\"/\\|?*", c)) c = '_';
    }
    while (!p_name.empty() && (p_name.back() == ' ' || p_name.back() == '.')) p_name.pop_back();
    while (!p_name.empty() && p_name.front() == ' ') p_name.erase(p_name.begin());
    return p_name;
}

static std::string _material_file_name(std::string p_name, uint32_t p_slot)
{
    p_name = _file_safe(std::move(p_name));
    if (p_name.empty()) p_name = "Material_" + std::to_string(p_slot);
    return p_name;
}

static uint64_t _scene_triangles(const aiScene* p_scene)
{
    uint64_t tris = 0;
    for (uint32_t i = 0; i < p_scene->mNumMeshes; i++) tris += p_scene->mMeshes[i]->mNumFaces;
    return tris;
}

static float _linear_to_srgb(float p_c)
{
    p_c = std::clamp(p_c, 0.0f, 1.0f);
    return p_c <= 0.0031308f ? p_c * 12.92f : 1.055f * std::pow(p_c, 1.0f / 2.4f) - 0.055f;
}

static glm::vec3 _base_color(const aiMaterial* p_mat)
{
    aiColor4D c(1.0f, 1.0f, 1.0f, 1.0f);
    if (p_mat->Get(AI_MATKEY_BASE_COLOR, c) != AI_SUCCESS) {
        aiColor3D d(1.0f, 1.0f, 1.0f);
        if (p_mat->Get(AI_MATKEY_COLOR_DIFFUSE, d) != AI_SUCCESS) return glm::vec3(1.0f);
        c = aiColor4D(d.r, d.g, d.b, 1.0f);
    }
    return glm::vec3(_linear_to_srgb(c.r), _linear_to_srgb(c.g), _linear_to_srgb(c.b));
}

static LMaterial _build_material(const std::vector<TextureCooker::Job>& p_textures, const aiMaterial* p_mat, const SlotMaps& p_maps)
{
    LMaterial m;
    int two_sided = 0;
    if (p_mat->Get(AI_MATKEY_TWOSIDED, two_sided) == AI_SUCCESS) m.two_sided = two_sided != 0;
    m.alpha_mode = _alpha_mode(p_mat);
    m.alpha_cutoff = _alpha_cutoff(p_mat);
    m.color = _base_color(p_mat);
    m.base_color_texture = _texture_guid(p_textures, p_maps.base);
    m.normal_texture = _texture_guid(p_textures, p_maps.normal);
    if (m.alpha_mode == AlphaMode::MASKED) m.mask_texture = m.base_color_texture;
    return m;
}

static std::vector<Guid> _import_materials(const ModelCooker::Job& p_job, const aiScene* p_scene, const std::vector<uint32_t>& p_slots, const std::vector<SlotMaps>& p_maps, const std::vector<TextureCooker::Job>& p_textures)
{
    struct Existing {
        Guid guid;
        std::string name;
        bool taken = false;
    };

    const std::string source = p_job.source.generic_string();
    std::vector<Existing> existing;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(p_job.dst_dir, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        if (it->path().extension() != ".lmaterial") continue;
        LMaterial m;
        if (m.load(it->path()) == Error::OK && m.import.source == source) existing.push_back({ m.guid, m.import.name });
    }

    std::vector<Guid> out(p_slots.size());
    for (uint32_t s = 0; s < (uint32_t)p_slots.size(); ++s) {
        const aiMaterial* mat = p_scene->mMaterials[p_slots[s]];
        aiString ai_name;
        mat->Get(AI_MATKEY_NAME, ai_name);
        const std::string original = ai_name.C_Str();

        bool reused = false;
        for (Existing& e : existing) {
            if (e.taken || e.name != original) continue;
            e.taken = true;
            out[s] = e.guid;
            reused = true;
            break;
        }
        if (reused) continue;

        const std::string name = _material_file_name(original, s);
        std::filesystem::path dst;
        for (uint32_t i = 0;; ++i) {
            const std::string candidate = i == 0 ? name : name + " " + std::to_string(i);
            dst = p_job.dst_dir / std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(candidate.data()), candidate.size())).concat(".lmaterial");
            if (!std::filesystem::exists(dst, ec) && !p_job.session->staged_exists(dst)) break;
        }

        LMaterial m = _build_material(p_textures, mat, p_maps[s]);
        m.guid = Guid::generate();
        m.import.source = source;
        m.import.name = original;
        if (m.save(p_job.session->stage(*p_job.project, dst, m.guid, false, false).asset) != Error::OK) {
            log_write("ModelCooker: failed to write '%s'.", dst.string().c_str());
            p_job.session->unstage(dst);
            continue;
        }
        out[s] = m.guid;
    }
    return out;
}

struct ImportLocation
{
    std::filesystem::path folder;
    std::filesystem::path lmesh;
};

static ImportLocation _import_location(const std::filesystem::path& p_dst_dir, const std::filesystem::path& p_src, const std::wstring& p_name)
{
    const std::wstring stem = p_name.empty() ? p_src.stem().wstring() : p_name;
    std::error_code ec;
    for (uint32_t i = 0;; ++i) {
        ImportLocation loc;
        loc.folder = p_dst_dir / (i == 0 ? stem : stem + L" " + std::to_wstring(i));
        loc.lmesh = loc.folder / (stem + L".lmesh");
        if (!std::filesystem::exists(loc.folder, ec)) return loc;

        for (auto it = std::filesystem::directory_iterator(loc.folder, ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
            if (it->path().extension() != ".lmesh") continue;
            MeshCooker::CookSettings settings;
            std::filesystem::path source;
            if (!MeshCooker::load_settings(it->path(), settings, source) || source.generic_string() != p_src.generic_string()) continue;
            loc.lmesh = it->path();
            return loc;
        }
    }
}

bool ModelCooker::_import_skeleton(const Job& p_job, const aiScene* p_scene, LSkeleton& r_skeleton)
{
    r_skeleton = {};
    if (!p_job.settings.mesh_settings.load_skeleton || !SkeletonCooker::build(p_scene, p_job.settings.mesh_settings, r_skeleton)) return false;
    r_skeleton.guid = p_job.mesh_guid;
    return true;
}

uint32_t ModelCooker::_import_animations(const Job& p_job, const aiScene* p_scene, const std::filesystem::path& p_dir, Guid p_skeleton, bool p_notify)
{
    LSkeleton built;
    const bool known = p_skeleton.valid() && SkeletonCooker::build(p_scene, p_job.settings.mesh_settings, built);
    const std::wstring stem = p_job.settings.name.empty() ? p_job.source.stem().wstring() : p_job.settings.name;
    uint32_t imported = 0;
    for (uint32_t a = 0; a < p_scene->mNumAnimations; a++) {
        if (p_job.session->step().cancelled()) break;
        const aiAnimation* anim = p_scene->mAnimations[a];
        LSkeleton found;
        const LSkeleton* skeleton = known ? &built : nullptr;
        Guid skeleton_guid = known ? p_skeleton : Guid{};
        if (!skeleton) {
            skeleton_guid = AnimationCooker::find_skeleton(*p_job.project, anim, found);
            if (skeleton_guid.valid()) skeleton = &found;
        }

        LAnimation clip;
        if (!AnimationCooker::build(p_scene, anim, p_job.settings.mesh_settings, skeleton, clip)) {
            log_write("ModelCooker: animation '%s' has no usable tracks.", anim->mName.C_Str());
            continue;
        }
        clip.skeleton = skeleton_guid;
        if (!skeleton_guid.valid()) log_write("ModelCooker: no skeleton matches the bones of animation '%s'. Import the character first.", anim->mName.C_Str());

        const std::wstring suffix = std::filesystem::path((const char8_t*)_file_safe(anim->mName.C_Str()).c_str()).wstring();
        const std::filesystem::path dst = p_dir / ((p_scene->mNumAnimations > 1 && !suffix.empty() ? stem + L"_" + suffix : stem) + L".lanim");
        AnimationCooker::Job job;
        job.source = p_job.source;
        job.clip = anim->mName.C_Str();
        job.translation = p_job.settings.mesh_settings.translation;
        job.rotation = p_job.settings.mesh_settings.rotation;
        job.scale = p_job.settings.mesh_settings.scale;
        std::error_code ec;
        if (std::filesystem::exists(dst, ec)) {
            try { job.loop = toml::parse_file(dst.string())[asset_type_section(AssetType::ANIMATION)]["loop"].value_or(true); }
            catch (const toml::parse_error&) {}
            AnimationCooker::read_authored(dst, clip);
        }
        clip_analyze(clip, skeleton, AnimationCooker::asset_name(dst));
        std::filesystem::path content_bin;
        if (AssetImportTracker::resolve_import(*p_job.project, AssetType::ANIMATION, dst, clip.guid, content_bin) != Error::OK) {
            log_write("ModelCooker: '%s' exists and is not an animation.", dst.string().c_str());
            continue;
        }
        const ImportSession::Staged staged = p_job.session->stage(*p_job.project, dst, clip.guid, true, p_notify);
        job.dst_lanim = staged.asset;
        job.content_bin = staged.content_bin;
        AnimationCooker::read_source_curves(p_job.source, job.clip, clip.duration, clip.frame_count, job.source_curves);
        if (AnimationCooker::cook(job, clip) != Error::OK) {
            p_job.session->unstage(dst);
            continue;
        }
        imported++;
    }
    return imported;
}

struct CollisionPlan
{
    bool cook = false;
    CollisionSettings settings;
    LCollision data;
};

static CollisionPlan _plan_collision(const ModelCooker::Job& p_job, const aiScene* p_scene)
{
    CollisionPlan plan;
    plan.settings = p_job.settings.mesh_settings.collision;
    bool skinned = false;
    for (uint32_t m = 0; m < p_scene->mNumMeshes && !skinned; m++) skinned = p_scene->mMeshes[m]->mNumBones > 0;
    skinned = skinned && p_job.settings.mesh_settings.load_skeleton;
    std::error_code ec;
    if (!std::filesystem::exists(p_job.dst_lmesh, ec)) {
        plan.settings = CollisionSettings{};
        plan.settings.type = CollisionType::SHAPES;
        if (!skinned) plan.settings.shapes.push_back(collision_generated_shape(CollisionType::MESH, COLLISION_ALL_SLOTS));
    } else if (skinned && plan.settings.type != CollisionType::SHAPES && !CollisionCooker::has_collision(p_job.dst_lmesh)) {
        plan.settings.type = CollisionType::NONE;
    }
    if (collision_settings_empty(plan.settings)) return plan;
    plan.cook = CollisionCooker::build(p_scene, plan.settings, MeshCooker::import_matrix(p_job.settings.mesh_settings), plan.data);
    return plan;
}

Error ModelCooker::_import(const Job& p_job)
{
    using enum Error;
    ImportSession& session = *p_job.session;
    const ImportStep root = session.step();

    Assimp::Importer importer;
    AssimpImportProgress* read_progress = new AssimpImportProgress();
    read_progress->step = root.sub(0.0f, READ_END);
    importer.SetProgressHandler(read_progress);
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    const aiScene* scene = importer.ReadFile(p_job.source.string(), MeshCooker::import_flags());
    if (root.cancelled()) return CANCELED;
    if (!scene) {
        log_write("ModelCooker: assimp failed for %s (%s)", p_job.source.string().c_str(), importer.GetErrorString());
        return FAILED;
    }
    fbx_to_meters(scene);
    if (scene->mNumMeshes == 0) {
        if (p_job.reimport || scene->mNumAnimations == 0) {
            log_write("ModelCooker: '%s' contains no mesh.", p_job.source.string().c_str());
            return FAILED;
        }
        const uint32_t imported = _import_animations(p_job, scene, p_job.anim_dir, {}, true);
        if (root.cancelled()) return CANCELED;
        root.report(1.0f);
        return imported ? OK : FAILED;
    }

    const std::vector<uint32_t> slots = MeshCooker::material_slots(scene);
    std::vector<Guid> assigned;
    Guid existing_guid;
    std::error_code ec;
    if (std::filesystem::exists(p_job.dst_lmesh, ec)) lmesh_asset_materials(p_job.dst_lmesh, existing_guid, assigned);
    assigned.resize(slots.size());
    const bool missing = std::any_of(assigned.begin(), assigned.end(), [](Guid g) { return !g.valid(); });
    const bool generate = p_job.settings.mesh_settings.generate_materials && missing;

    std::vector<SlotMaps> maps;
    std::vector<TextureCooker::Job> textures;
    std::vector<std::filesystem::path> texture_finals;
    if (generate) {
        const std::filesystem::path source_dir = p_job.source.parent_path();
        for (uint32_t index : slots) maps.push_back(_resolve_maps(scene->mMaterials[index], source_dir, p_job.source));
        textures = _texture_jobs(p_job, maps, texture_finals);
    }

    std::vector<uint64_t> tex_cost(textures.size());
    const uint64_t mesh_cost = std::max<uint64_t>(_scene_triangles(scene) * MESH_COST_PER_TRI, 1);
    uint64_t total_cost = mesh_cost;
    for (size_t i = 0; i < textures.size(); i++) total_cost += tex_cost[i] = TextureCooker::cost(textures[i].source, textures[i].settings);
    const float work_span = 1.0f - READ_END - SAVE_SHARE;
    float at = READ_END;
    auto next_step = [&](uint64_t p_cost) {
        const float from = at;
        at += work_span * (float)((double)p_cost / (double)total_cost);
        return root.sub(from, at);
    };

    for (size_t i = 0; i < textures.size(); i++) {
        TextureCooker::Job& tex = textures[i];
        tex.step = next_step(tex_cost[i]);
        const Error err = TextureCooker::_cook(tex);
        if (root.cancelled()) return CANCELED;
        if (err == OK) continue;
        log_write("ModelCooker: failed to cook texture '%s'.", tex.source.string().c_str());
        session.unstage(texture_finals[i]);
        tex.guid = {};
    }
    if (generate) {
        const std::vector<Guid> imported = _import_materials(p_job, scene, slots, maps, textures);
        for (size_t s = 0; s < imported.size() && s < assigned.size(); ++s) {
            if (!assigned[s].valid()) assigned[s] = imported[s];
        }
    }

    CollisionPlan collision = _plan_collision(p_job, scene);
    MeshCooker::Job mesh;
    mesh.source = p_job.source;
    LSkeleton skeleton_data;
    if (_import_skeleton(p_job, scene, skeleton_data)) mesh.skeleton_data = &skeleton_data;
    if (collision.cook) mesh.collision = collision.data.to_payload();
    mesh.guid = p_job.mesh_guid;
    mesh.settings = p_job.settings.mesh_settings;
    mesh.settings.collision = collision.settings;
    mesh.materials = assigned;
    const ImportSession::Staged mesh_staged = session.stage(*p_job.project, p_job.dst_lmesh, p_job.mesh_guid, true, true);
    mesh.dst_lmesh = mesh_staged.asset;
    mesh.content_bin = mesh_staged.content_bin;
    mesh.step = next_step(mesh_cost);
    if (const Error err = MeshCooker::cook_scene(mesh, scene); err != OK) return err;
    if (!p_job.reimport) _import_animations(p_job, scene, p_job.dst_dir, mesh.skeleton_data ? p_job.mesh_guid : Guid{}, false);

    root.report(1.0f);
    return OK;
}

void ModelCooker::import_async(EditorContext& ctx, const std::filesystem::path& p_src, const std::filesystem::path& p_dst_dir, const Settings& p_settings)
{
    const ImportLocation loc = _import_location(p_dst_dir, p_src, p_settings.name);

    Job job;
    job.project = ctx.project;
    job.source = p_src;
    job.dst_dir = loc.folder;
    job.anim_dir = p_dst_dir;
    job.settings = p_settings;
    job.dst_lmesh = loc.lmesh;

    std::filesystem::path mesh_content_bin;
    if (AssetImportTracker::resolve_import(*ctx.project, AssetType::MESH, job.dst_lmesh, job.mesh_guid, mesh_content_bin) != Error::OK) {
        log_write("Model import failed: %s", p_src.string().c_str());
        return;
    }
    _launch(ctx, job, job.dst_dir);
}

Error ModelCooker::_launch(EditorContext& ctx, Job& r_job, const std::filesystem::path& p_session_dst)
{
    std::shared_ptr<ImportSession> session = ctx.imports->begin(*ctx.project, p_session_dst);
    if (!session) return Error::FAILED;
    r_job.session = session.get();
    job_system().run_background_owned([job = r_job, session]{
        session->finish(ModelCooker::_import(job));
    }, nullptr, "Model Import");
    return Error::OK;
}

Error ModelCooker::reimport(EditorContext& ctx, const std::filesystem::path& p_lmesh, const Settings* p_override)
{
    using enum Error;
    const AssetInfo info = read_asset_info(p_lmesh);
    if (!info.valid() || info.type != AssetType::MESH) return FAILED;

    Job job;
    std::filesystem::path source;
    if (!MeshCooker::load_settings(p_lmesh, job.settings.mesh_settings, source)) {
        log_write("Reimport failed: '%s' has no import source.", p_lmesh.filename().string().c_str());
        return FAILED;
    }
    std::error_code ec;
    if (!std::filesystem::exists(source, ec)) {
        log_write("Reimport failed: source '%s' no longer exists.", source.string().c_str());
        return FAILED;
    }

    const std::filesystem::path folder = p_lmesh.parent_path();
    job.project = ctx.project;
    job.source = source;
    job.dst_dir = folder;
    job.anim_dir = folder.parent_path();
    job.dst_lmesh = p_lmesh;
    job.mesh_guid = info.guid;
    job.settings.name = p_lmesh.stem().wstring();
    job.reimport = true;
    if (p_override) job.settings.mesh_settings = p_override->mesh_settings;

    if (_launch(ctx, job, p_lmesh) != OK) return FAILED;
    log_write("Reimporting '%s' from '%s'.", p_lmesh.filename().string().c_str(), source.string().c_str());
    return OK;
}

}
