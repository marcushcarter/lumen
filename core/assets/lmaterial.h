#pragma once
#include <core/assets/asset_common.h>
#include <core/assets/guid.h>
#include <core/base/error.h>
#include <cstdint>
#include <filesystem>
#include <glm/vec3.hpp>
#include <string>
#include <type_traits>

namespace lumen {

enum class AlphaMode : uint8_t { NONE, MASKED, BLEND };

enum class ShadingModel : uint8_t { DEFAULT_LIT, UNLIT, COUNT };

const char* alpha_mode_name(AlphaMode p_mode);
AlphaMode alpha_mode_from_name(const std::string& p_name, AlphaMode p_fallback);
const char* shading_model_name(ShadingModel p_model);
ShadingModel shading_model_from_name(const std::string& p_name, ShadingModel p_fallback);

struct LMaterialParams
{
    ShadingModel shading_model = ShadingModel::DEFAULT_LIT;
    AlphaMode alpha_mode = AlphaMode::NONE;
    bool two_sided = false;
    TextureChannel mask_channel = TextureChannel::A;
    TextureChannel roughness_channel = TextureChannel::G;
    TextureChannel metallic_channel = TextureChannel::B;
    TextureChannel ao_channel = TextureChannel::R;

    Guid mask_texture;
    float alpha_cutoff = 0.5f;

    glm::vec3 color = glm::vec3(1.0f);
    Guid base_color_texture;
    Guid normal_texture;
    float normal_scale = 1.0f;
    float roughness = 0.5f;
    Guid roughness_texture;
    float metallic = 0.0f;
    Guid metallic_texture;
    glm::vec3 emissive_color = glm::vec3(1.0f);
    Guid emissive_texture;
    float emissive_intensity = 0.0f;
    Guid ao_texture;
    float ao_strength = 1.0f;

    bool operator==(const LMaterialParams&) const = default;
};

static_assert(std::is_trivially_copyable_v<LMaterialParams>, "must be blittable");

struct LMaterial : LMaterialParams
{
    struct ImportRecord {
        std::string source;
        std::string name;

        bool operator==(const ImportRecord&) const = default;
    };

    Guid guid;
    ImportRecord import;

    template <typename F>
    void for_each_texture(F&& p_fn) const
    {
        for (const Guid g : { mask_texture, base_color_texture, normal_texture, roughness_texture, metallic_texture, emissive_texture, ao_texture }) {
            if (g.valid()) p_fn(g);
        }
    }

    Error load(const std::filesystem::path& p_path);
    Error save(const std::filesystem::path& p_path) const;
    Error load_cooked(const std::filesystem::path& p_path);
    Error save_cooked(const std::filesystem::path& p_path) const;

    bool operator==(const LMaterial&) const = default;
};

}
