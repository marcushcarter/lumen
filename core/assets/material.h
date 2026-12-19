#pragma once
#include <core/assets/asset_common.h>
#include <core/assets/guid.h>
#include <core/base/error.h>
#include <cstdint>
#include <filesystem>
#include <glm/vec3.hpp>
#include <string>
#include <type_traits>

namespace hh {

enum class AlphaMode : uint8_t { NONE, MASKED, BLEND };

enum class ShadingModel : uint8_t { DEFAULT_LIT, UNLIT, COUNT };

const char* alpha_mode_name(AlphaMode p_mode);
AlphaMode alpha_mode_from_name(const std::string& p_name, AlphaMode p_fallback);
const char* shading_model_name(ShadingModel p_model);
ShadingModel shading_model_from_name(const std::string& p_name, ShadingModel p_fallback);

struct MaterialParams
{
    AlphaMode alpha_mode = AlphaMode::NONE;
    bool two_sided = false;
    TextureChannel mask_channel = TextureChannel::A;
    Guid mask_texture;
    float alpha_cutoff = 0.5f;
    glm::vec3 color = glm::vec3(1.0f);

    bool operator==(const MaterialParams&) const = default;
};

static_assert(std::is_trivially_copyable_v<MaterialParams>, "must be blittable");

struct Material : MaterialParams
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
        if (mask_texture.valid()) p_fn(mask_texture);
    }

    Error load(const std::filesystem::path& p_path);
    Error save(const std::filesystem::path& p_path) const;
    Error load_cooked(const std::filesystem::path& p_path);
    Error save_cooked(const std::filesystem::path& p_path) const;

    bool operator==(const Material&) const = default;
};

}
