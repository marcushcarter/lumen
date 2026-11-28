#include <editor/assets/import/animation_cooker.h>
#include <editor/assets/import/asset_import_tracker.h>
#include <editor/assets/import/clip_analyzer.h>
#include <editor/assets/import/model_cooker.h>
#include <editor/application/editor_context.h>
#include <core/assets/asset_common.h>
#include <core/base/error.h>
#include <core/base/jobs.h>
#include <core/io/file_io.h>
#include <core/project/project.h>
#include <assimp/config.h>
#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <glm/gtc/matrix_transform.hpp>
#include <ufbx.h>
#include <algorithm>
#include <cctype>
#include <string_view>
#include <cmath>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace lumen {

static mat4 _to_glm(const aiMatrix4x4& m)
{
    return mat4(m.a1, m.b1, m.c1, m.d1, m.a2, m.b2, m.c2, m.d2, m.a3, m.b3, m.c3, m.d3, m.a4, m.b4, m.c4, m.d4);
}

static JointTransform _decompose(const mat4& p_m)
{
    JointTransform t;
    t.translation = vec3(p_m[3]);
    t.scale = vec3(length(vec3(p_m[0])), length(vec3(p_m[1])), length(vec3(p_m[2])));
    if (determinant(mat3(p_m)) < 0.0f) t.scale.x = -t.scale.x;
    mat3 rot(1.0f);
    for (int c = 0; c < 3; c++) {
        if (t.scale[c] != 0.0f) rot[c] = vec3(p_m[c]) / t.scale[c];
    }
    t.rotation = normalize(quat_cast(rot));
    return t;
}

template <class Key>
static uint32_t _key_before(const Key* p_keys, uint32_t p_count, double p_time)
{
    uint32_t i = 0;
    while (i + 1 < p_count && p_keys[i + 1].mTime <= p_time) i++;
    return i;
}

static vec3 _vector_at(const aiVectorKey* p_keys, uint32_t p_count, double p_time, vec3 p_fallback)
{
    if (p_count == 0) return p_fallback;
    const uint32_t i = _key_before(p_keys, p_count, p_time);
    const aiVector3D& a = p_keys[i].mValue;
    if (i + 1 >= p_count || p_time <= p_keys[i].mTime) return vec3(a.x, a.y, a.z);
    const aiVector3D& b = p_keys[i + 1].mValue;
    const float t = (float)((p_time - p_keys[i].mTime) / (p_keys[i + 1].mTime - p_keys[i].mTime));
    return mix(vec3(a.x, a.y, a.z), vec3(b.x, b.y, b.z), t);
}

static quat _rotation_at(const aiQuatKey* p_keys, uint32_t p_count, double p_time, quat p_fallback)
{
    if (p_count == 0) return p_fallback;
    const uint32_t i = _key_before(p_keys, p_count, p_time);
    const aiQuaternion& a = p_keys[i].mValue;
    if (i + 1 >= p_count || p_time <= p_keys[i].mTime) return normalize(quat(a.w, a.x, a.y, a.z));
    const aiQuaternion& b = p_keys[i + 1].mValue;
    const float t = (float)((p_time - p_keys[i].mTime) / (p_keys[i + 1].mTime - p_keys[i].mTime));
    return normalize(slerp(quat(a.w, a.x, a.y, a.z), quat(b.w, b.x, b.y, b.z), t));
}

bool AnimationCooker::build(const aiScene* p_scene, const aiAnimation* p_anim, const MeshCooker::CookSettings& p_settings, const LSkeleton* p_skeleton, LAnimation& r_clip)
{
    r_clip = {};
    if (!p_scene || !p_scene->mRootNode || !p_anim || p_anim->mNumChannels == 0) return false;

    const double ticks = p_anim->mTicksPerSecond > 0.0 ? p_anim->mTicksPerSecond : 25.0;
    r_clip.duration = (float)std::max(p_anim->mDuration / ticks, 0.0);
    r_clip.sample_rate = SAMPLE_RATE;
    r_clip.frame_count = std::min((uint32_t)std::ceil(r_clip.duration * SAMPLE_RATE - 1.0e-3f) + 1u, ANIM_MAX_FRAMES);

    std::unordered_map<std::string, const aiNodeAnim*> channels;
    for (uint32_t c = 0; c < p_anim->mNumChannels; c++) channels.emplace(p_anim->mChannels[c]->mNodeName.C_Str(), p_anim->mChannels[c]);

    std::unordered_set<std::string> joints;
    if (p_skeleton) joints.insert(p_skeleton->names.begin(), p_skeleton->names.end());
    else for (const auto& [name, channel] : channels) joints.insert(name);

    auto is_top = [&](const aiNode* p_node) {
        for (const aiNode* n = p_node->mParent; n; n = n->mParent) {
            if (joints.contains(n->mName.C_Str())) return false;
        }
        return true;
    };
    auto local_at = [&](const aiNode* p_node, double p_time) {
        const JointTransform rest = _decompose(_to_glm(p_node->mTransformation));
        auto it = channels.find(p_node->mName.C_Str());
        if (it == channels.end()) return rest;
        const aiNodeAnim* ch = it->second;
        JointTransform t;
        t.translation = _vector_at(ch->mPositionKeys, ch->mNumPositionKeys, p_time, rest.translation);
        t.rotation = _rotation_at(ch->mRotationKeys, ch->mNumRotationKeys, p_time, rest.rotation);
        t.scale = _vector_at(ch->mScalingKeys, ch->mNumScalingKeys, p_time, rest.scale);
        return t;
    };

    std::vector<const aiNode*> targets;
    std::unordered_set<const aiNode*> added;
    for (uint32_t c = 0; c < p_anim->mNumChannels; c++) {
        const aiNode* node = p_scene->mRootNode->FindNode(p_anim->mChannels[c]->mNodeName);
        if (node && joints.contains(node->mName.C_Str()) && added.insert(node).second) targets.push_back(node);
    }
    for (const std::string& name : joints) {
        const aiNode* node = p_scene->mRootNode->FindNode(name.c_str());
        if (!node || added.contains(node) || !is_top(node)) continue;
        bool animated = false;
        for (const aiNode* n = node->mParent; n && !animated; n = n->mParent) animated = channels.contains(n->mName.C_Str());
        if (animated && added.insert(node).second) targets.push_back(node);
    }

    const mat4 import = translate(mat4(1.0f), p_settings.translation) * mat4_cast(quat(radians(p_settings.rotation))) * glm::scale(mat4(1.0f), vec3(p_settings.scale));
    for (const aiNode* node : targets) {
        if (r_clip.tracks.size() >= ANIM_MAX_TRACKS) break;
        const bool top = is_top(node);
        r_clip.tracks.push_back(node->mName.C_Str());
        for (uint32_t f = 0; f < r_clip.frame_count; f++) {
            const double time = std::min((double)f / SAMPLE_RATE, (double)r_clip.duration) * ticks;
            if (!top) {
                r_clip.samples.push_back(local_at(node, time));
                continue;
            }
            mat4 world(1.0f);
            for (const aiNode* n = node; n; n = n->mParent) world = local_at(n, time).matrix() * world;
            r_clip.samples.push_back(_decompose(import * world));
        }
    }
    return !r_clip.tracks.empty();
}

Guid AnimationCooker::find_skeleton(const Project& p_project, const aiAnimation* p_anim, LSkeleton& r_skeleton)
{
    std::unordered_set<std::string> channels;
    for (uint32_t c = 0; c < p_anim->mNumChannels; c++) channels.insert(p_anim->mChannels[c]->mNodeName.C_Str());

    uint32_t best = 0;
    uint32_t best_joints = UINT32_MAX;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(p_project.assets_dir, std::filesystem::directory_options::skip_permission_denied, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (it->path().extension() != ".lmesh") continue;
        const AssetInfo info = read_asset_info(it->path());
        if (!info.valid() || info.type != AssetType::MESH) continue;
        LSkeleton skeleton;
        if (skeleton.load_cooked(p_project.content_path(info.guid)) != Error::OK) continue;
        uint32_t overlap = 0;
        for (const std::string& n : skeleton.names) overlap += channels.contains(n) ? 1u : 0u;
        if (overlap < best || (overlap == best && skeleton.joint_count() >= best_joints) || overlap * 2 < (uint32_t)channels.size()) continue;
        best = overlap;
        best_joints = skeleton.joint_count();
        r_skeleton = std::move(skeleton);
    }
    return best ? r_skeleton.guid : Guid{};
}

static void _read_curves(const toml::array* p_curves, std::vector<ClipCurve>& r_curves)
{
    r_curves.clear();
    if (!p_curves) return;
    for (const toml::node& n : *p_curves) {
        const toml::table* t = n.as_table();
        if (!t) continue;
        ClipCurve c;
        c.name = (*t)["name"].value_or(std::string());
        if (const toml::array* keys = (*t)["keys"].as_array()) {
            for (const toml::node& k : *keys) {
                const toml::array* pair = k.as_array();
                if (!pair || pair->size() != 2) continue;
                c.keys.push_back(vec2((float)(*pair)[0].value_or(0.0), (float)(*pair)[1].value_or(0.0)));
            }
        }
        std::sort(c.keys.begin(), c.keys.end(), [](const vec2& a, const vec2& b) { return a.x < b.x; });
        r_curves.push_back(std::move(c));
    }
}

static toml::array _write_curves(const std::vector<ClipCurve>& p_curves)
{
    toml::array curves;
    for (const ClipCurve& c : p_curves) {
        toml::array keys;
        for (const vec2& k : c.keys) keys.push_back(toml::array{ static_cast<double>(k.x), static_cast<double>(k.y) });
        curves.push_back(toml::table{ { "name", c.name }, { "keys", std::move(keys) } });
    }
    return curves;
}

void AnimationCooker::read_source(const toml::table& p_section, std::vector<ClipCurve>& r_curves)
{
    _read_curves(p_section["source_curves"].as_array(), r_curves);
}

void AnimationCooker::merge_curves(std::vector<ClipCurve>& r_curves, const std::vector<ClipCurve>& p_source)
{
    const size_t authored = r_curves.size();
    for (const ClipCurve& s : p_source) {
        bool taken = false;
        for (size_t i = 0; i < authored && !taken; ++i) taken = r_curves[i].name == s.name;
        if (!taken) r_curves.push_back(s);
    }
}

void AnimationCooker::read_source_curves(const std::filesystem::path& p_source, const std::string& p_clip, float p_duration, uint32_t p_frames, std::vector<ClipCurve>& r_curves)
{
    r_curves.clear();
    std::string ext = p_source.extension().string();
    for (char& c : ext) c = (char)std::tolower((unsigned char)c);
    if (ext != ".fbx" || p_frames == 0) return;

    ufbx_load_opts opts = {};
    opts.ignore_geometry = true;
    opts.ignore_embedded = true;
    ufbx_error error = {};
    const std::u8string file = p_source.u8string();
    ufbx_scene* scene = ufbx_load_file_len((const char*)file.data(), file.size(), &opts, &error);
    if (!scene) {
        log_write("AnimationCooker: couldn't read the curves of '%s'.", p_source.string().c_str());
        return;
    }
    const ufbx_anim_stack* stack = nullptr;
    for (size_t i = 0; i < scene->anim_stacks.count && !stack; ++i) {
        const ufbx_anim_stack* s = scene->anim_stacks.data[i];
        if (std::string_view(s->name.data, s->name.length) == p_clip) stack = s;
    }
    if (!stack && scene->anim_stacks.count == 1) stack = scene->anim_stacks.data[0];
    if (stack) {
        for (size_t l = 0; l < stack->layers.count; ++l) {
            const ufbx_anim_layer* layer = stack->layers.data[l];
            for (size_t p = 0; p < layer->anim_props.count; ++p) {
                const ufbx_anim_prop& ap = layer->anim_props.data[p];
                if (!ap.element || !ap.anim_value || !ap.anim_value->curves[0]) continue;
                const ufbx_prop* prop = ufbx_find_prop_len(&ap.element->props, ap.prop_name.data, ap.prop_name.length);
                if (!prop || !(prop->flags & UFBX_PROP_FLAG_USER_DEFINED)) continue;
                std::string name(ap.prop_name.data, ap.prop_name.length);
                bool seen = false;
                for (const ClipCurve& c : r_curves) seen = seen || c.name == name;
                if (seen) continue;
                ClipCurve curve;
                curve.name = std::move(name);
                bool varies = false;
                for (uint32_t f = 0; f < p_frames; ++f) {
                    const float t = std::min((float)f / SAMPLE_RATE, p_duration);
                    const float v = (float)ufbx_evaluate_curve(ap.anim_value->curves[0], stack->time_begin + (double)t, prop->value_real);
                    varies = varies || (!curve.keys.empty() && std::abs(v - curve.keys.front().y) > 1e-5f);
                    curve.keys.push_back(vec2(t, v));
                }
                if (!varies) curve.keys.resize(1);
                r_curves.push_back(std::move(curve));
            }
        }
    }
    ufbx_free_scene(scene);
}

void AnimationCooker::read_authored(const toml::table& p_section, LAnimation& r_clip)
{
    r_clip.events.clear();
    r_clip.curves.clear();
    if (const toml::array* events = p_section["events"].as_array()) {
        for (const toml::node& n : *events) {
            const toml::table* t = n.as_table();
            if (!t) continue;
            ClipEvent e;
            e.name = (*t)["name"].value_or(std::string());
            e.time = (float)(*t)["time"].value_or(0.0);
            r_clip.events.push_back(std::move(e));
        }
    }
    _read_curves(p_section["curves"].as_array(), r_clip.curves);
}

void AnimationCooker::read_authored(const std::filesystem::path& p_lanim, LAnimation& r_clip)
{
    toml::table tbl;
    try { tbl = toml::parse_file(p_lanim.string()); }
    catch (const toml::parse_error&) { return; }
    if (const toml::table* section = tbl[asset_type_section(AssetType::ANIMATION)].as_table()) read_authored(*section, r_clip);
}

void AnimationCooker::write_authored(toml::table& r_section, const LAnimation& p_clip)
{
    r_section.erase("events");
    r_section.erase("curves");
    if (!p_clip.events.empty()) {
        toml::array events;
        for (const ClipEvent& e : p_clip.events) events.push_back(toml::table{ { "name", e.name }, { "time", static_cast<double>(e.time) } });
        r_section.insert_or_assign("events", std::move(events));
    }
    if (!p_clip.curves.empty()) r_section.insert_or_assign("curves", _write_curves(p_clip.curves));
}

std::string AnimationCooker::asset_name(const std::filesystem::path& p_lanim)
{
    const std::u8string stem = p_lanim.stem().u8string();
    return std::string(stem.begin(), stem.end());
}

Error AnimationCooker::cook(const Job& p_job, const LAnimation& p_clip)
{
    using enum Error;
    LAnimation cooked = p_clip;
    merge_curves(cooked.curves, p_job.source_curves);
    if (cooked.save_cooked(p_job.content_bin) != OK) {
        log_write("AnimationCooker: failed to write '%s'.", p_job.content_bin.string().c_str());
        return FAILED;
    }

    toml::table tbl {
        { "asset", toml::table{
            { "version", static_cast<int64_t>(LASSET_VERSION) },
            { "guid", p_clip.guid.to_string() },
            { "type", static_cast<int64_t>(AssetType::ANIMATION) } }},
        { "import", toml::table{
            { "source", p_job.source.generic_string() },
            { "clip", p_job.clip },
            { "translation", toml::array{ p_job.translation.x, p_job.translation.y, p_job.translation.z } },
            { "rotation", toml::array{ p_job.rotation.x, p_job.rotation.y, p_job.rotation.z } },
            { "scale", static_cast<double>(p_job.scale) } }},
        { std::string(asset_type_section(AssetType::ANIMATION)), toml::table{
            { "skeleton", p_clip.skeleton.to_string() },
            { "loop", p_job.loop },
            { "duration", static_cast<double>(p_clip.duration) },
            { "frames", static_cast<int64_t>(p_clip.frame_count) },
            { "tracks", static_cast<int64_t>(p_clip.track_count()) } }},
    };
    if (toml::table* section = tbl[asset_type_section(AssetType::ANIMATION)].as_table()) {
        write_authored(*section, p_clip);
        if (!p_job.source_curves.empty()) section->insert_or_assign("source_curves", _write_curves(p_job.source_curves));
    }
    std::ostringstream ss;
    ss << tbl;
    return write_file_atomic(p_job.dst_lanim, ss.str()) ? OK : FAILED;
}

static vec3 _read_vec3(const toml::node_view<toml::node>& p_node, const vec3& p_fallback)
{
    const toml::array* arr = p_node.as_array();
    if (!arr || arr->size() != 3) return p_fallback;
    vec3 v = p_fallback;
    for (size_t i = 0; i < 3; i++) v[(int)i] = (float)(*arr)[i].value_or((double)p_fallback[(int)i]);
    return v;
}

bool AnimationCooker::load_record(const std::filesystem::path& p_lanim, Record& r_record)
{
    toml::table tbl;
    try { tbl = toml::parse_file(p_lanim.string()); }
    catch (const toml::parse_error&) { return false; }
    const toml::node_view<toml::node> rec = tbl["import"];
    const std::string source = rec["source"].value_or(std::string());
    if (source.empty()) return false;

    const toml::node_view<toml::node> anim = tbl[asset_type_section(AssetType::ANIMATION)];
    r_record.source = std::filesystem::path(source);
    r_record.clip = rec["clip"].value_or(std::string());
    r_record.loop = anim["loop"].value_or(true);
    r_record.skeleton = Guid::from_string(anim["skeleton"].value_or(std::string()));
    r_record.settings.translation = _read_vec3(rec["translation"], r_record.settings.translation);
    r_record.settings.rotation = _read_vec3(rec["rotation"], r_record.settings.rotation);
    r_record.settings.scale = (float)rec["scale"].value_or((double)r_record.settings.scale);
    LAnimation authored;
    if (const toml::table* section = anim.as_table()) read_authored(*section, authored);
    r_record.events = std::move(authored.events);
    r_record.curves = std::move(authored.curves);
    r_record.name = asset_name(p_lanim);
    return true;
}

static const aiAnimation* _find_clip(const aiScene* p_scene, const std::string& p_clip)
{
    for (uint32_t a = 0; a < p_scene->mNumAnimations; a++) {
        if (p_clip == p_scene->mAnimations[a]->mName.C_Str()) return p_scene->mAnimations[a];
    }
    return p_clip.empty() && p_scene->mNumAnimations == 1 ? p_scene->mAnimations[0] : nullptr;
}

static Error _reimport_clip(const Project& p_project, const AnimationCooker::Record& p_record, Guid p_guid, const AnimationCooker::Job& p_job, const ImportStep& p_step)
{
    using enum Error;
    Assimp::Importer importer;
    importer.SetPropertyBool(AI_CONFIG_IMPORT_FBX_PRESERVE_PIVOTS, false);
    const aiScene* scene = importer.ReadFile(p_record.source.string(), MeshCooker::import_flags());
    if (p_step.cancelled()) return CANCELED;
    if (!scene) {
        log_write("AnimationCooker: assimp failed for %s (%s)", p_record.source.string().c_str(), importer.GetErrorString());
        return FAILED;
    }
    ModelCooker::fbx_to_meters(scene);
    p_step.report(0.5f);

    const aiAnimation* anim = _find_clip(scene, p_record.clip);
    if (!anim) {
        log_write("AnimationCooker: '%s' no longer has a clip named '%s'.", p_record.source.string().c_str(), p_record.clip.c_str());
        return FAILED;
    }

    LSkeleton skeleton;
    Guid skeleton_guid;
    if (p_record.skeleton.valid() && skeleton.load_cooked(p_project.content_path(p_record.skeleton)) == OK) skeleton_guid = p_record.skeleton;
    else skeleton_guid = AnimationCooker::find_skeleton(p_project, anim, skeleton);

    LAnimation clip;
    if (!AnimationCooker::build(scene, anim, p_record.settings, skeleton_guid.valid() ? &skeleton : nullptr, clip)) {
        log_write("AnimationCooker: animation '%s' has no usable tracks.", anim->mName.C_Str());
        return FAILED;
    }
    clip.guid = p_guid;
    clip.skeleton = skeleton_guid;
    clip_analyze(clip, skeleton_guid.valid() ? &skeleton : nullptr, p_record.name);
    clip.events = p_record.events;
    clip.curves = p_record.curves;
    AnimationCooker::Job job = p_job;
    AnimationCooker::read_source_curves(p_record.source, p_record.clip, clip.duration, clip.frame_count, job.source_curves);
    const Error err = AnimationCooker::cook(job, clip);
    p_step.report(1.0f);
    return err;
}

Error AnimationCooker::reimport(EditorContext& ctx, const std::filesystem::path& p_lanim, const MeshCooker::CookSettings* p_override)
{
    using enum Error;
    Record record;
    if (!load_record(p_lanim, record)) {
        log_write("Reimport failed: '%s' has no import source.", p_lanim.filename().string().c_str());
        return FAILED;
    }
    if (p_override) {
        record.settings.translation = p_override->translation;
        record.settings.rotation = p_override->rotation;
        record.settings.scale = p_override->scale;
    }
    std::error_code ec;
    if (!std::filesystem::exists(record.source, ec)) {
        log_write("Reimport failed: source '%s' no longer exists.", record.source.string().c_str());
        return FAILED;
    }
    const AssetInfo info = read_asset_info(p_lanim);
    if (!info.valid() || info.type != AssetType::ANIMATION) return FAILED;

    std::shared_ptr<ImportSession> session = ctx.imports->begin(*ctx.project, p_lanim);
    if (!session) return FAILED;
    const ImportSession::Staged staged = session->stage(*ctx.project, p_lanim, info.guid, true, true);

    Job job;
    job.source = record.source;
    job.dst_lanim = staged.asset;
    job.content_bin = staged.content_bin;
    job.clip = record.clip;
    job.loop = record.loop;
    job.translation = record.settings.translation;
    job.rotation = record.settings.rotation;
    job.scale = record.settings.scale;

    const Project* project = ctx.project;
    const Guid guid = info.guid;
    job_system().run_background_owned([project, record, guid, job, session]{
        session->finish(_reimport_clip(*project, record, guid, job, session->step()));
    }, nullptr, "Animation Reimport");
    log_write("Reimporting '%s' from '%s'.", p_lanim.filename().string().c_str(), record.source.string().c_str());
    return OK;
}

}
