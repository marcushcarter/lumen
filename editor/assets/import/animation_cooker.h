#pragma once
#include <editor/assets/import/mesh_cooker.h>
#include <core/assets/anim.h>
#include <toml++/toml.hpp>
#include <filesystem>
#include <string>
#include <vector>

struct aiAnimation;
struct aiScene;

namespace hh {

struct Project;
struct EditorContext;

struct AnimationCooker
{
    static constexpr float SAMPLE_RATE = 30.0f;

    struct Job {
        std::filesystem::path source;
        std::filesystem::path dst_anim_asset;
        std::filesystem::path content_bin;
        std::string clip;
        vec3 translation = vec3(0.0f);
        vec3 rotation = vec3(0.0f);
        float scale = 1.0f;
        std::vector<ClipCurve> source_curves;
    };

    struct Record {
        std::filesystem::path source;
        std::string clip;
        Guid skeleton;
        MeshCooker::CookSettings settings;
        std::string name;
        std::vector<ClipEvent> events;
        std::vector<ClipCurve> curves;
    };

    static bool build(const aiScene* p_scene, const aiAnimation* p_anim, const MeshCooker::CookSettings& p_settings, const Skeleton* p_skeleton, Animation& r_clip);
    static Guid find_skeleton(const Project& p_project, const aiAnimation* p_anim, Skeleton& r_skeleton);
    static Error cook(const Job& p_job, const Animation& p_clip);
    static void read_authored(const toml::table& p_section, Animation& r_clip);
    static void read_authored(const std::filesystem::path& p_anim_asset, Animation& r_clip);
    static void write_authored(toml::table& r_section, const Animation& p_clip);
    static void read_source(const toml::table& p_section, std::vector<ClipCurve>& r_curves);
    static void read_source_curves(const std::filesystem::path& p_source, const std::string& p_clip, float p_duration, uint32_t p_frames, std::vector<ClipCurve>& r_curves);
    static void merge_curves(std::vector<ClipCurve>& r_curves, const std::vector<ClipCurve>& p_source);
    static std::string asset_name(const std::filesystem::path& p_anim_asset);
    static bool load_record(const std::filesystem::path& p_anim_asset, Record& r_record);
    static Error reimport(EditorContext& ctx, const std::filesystem::path& p_anim_asset, const MeshCooker::CookSettings* p_override = nullptr);
};

}
