#pragma once
#include <core/assets/guid.h>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <filesystem>
#include <vector>

namespace hh {

enum class AssetType : uint32_t {
    NONE = 0,
    TEXTURE,
    MESH,
    MATERIAL = 4,
    ANIMATION = 6,
    SCENE = 9,
    TERRAIN = 10,
    TEMPLATE = 11,
    LOCOMOTION = 13,
    TERRAIN_SOURCE = 14,
};

inline constexpr uint32_t ASSET_VERSION = 1;
inline constexpr uint32_t COOKED_PAYLOAD_MAX = 64u * 1024 * 1024;

inline AssetType asset_type_from_u32(uint32_t p_v)
{
    switch (p_v) {
        case static_cast<uint32_t>(AssetType::TEXTURE): return AssetType::TEXTURE;
        case static_cast<uint32_t>(AssetType::MESH): return AssetType::MESH;
        case static_cast<uint32_t>(AssetType::MATERIAL): return AssetType::MATERIAL;
        case static_cast<uint32_t>(AssetType::ANIMATION): return AssetType::ANIMATION;
        case static_cast<uint32_t>(AssetType::SCENE): return AssetType::SCENE;
        case static_cast<uint32_t>(AssetType::TERRAIN): return AssetType::TERRAIN;
        case static_cast<uint32_t>(AssetType::TEMPLATE): return AssetType::TEMPLATE;
        case static_cast<uint32_t>(AssetType::LOCOMOTION): return AssetType::LOCOMOTION;
        case static_cast<uint32_t>(AssetType::TERRAIN_SOURCE): return AssetType::TERRAIN_SOURCE;
        default: return AssetType::NONE;
    }
}

enum class TextureChannel : uint8_t { R, G, B, A };

inline const char* texture_channel_name(TextureChannel p_channel)
{
    static const char* NAMES[] = { "R", "G", "B", "A" };
    return (uint8_t)p_channel <= (uint8_t)TextureChannel::A ? NAMES[(uint8_t)p_channel] : "A";
}

inline TextureChannel texture_channel_from_name(std::string_view p_name, TextureChannel p_fallback)
{
    for (uint8_t i = 0; i <= (uint8_t)TextureChannel::A; ++i) {
        if (p_name == texture_channel_name((TextureChannel)i)) return (TextureChannel)i;
    }
    return p_fallback;
}

inline std::string_view asset_type_section(AssetType p_type)
{
    switch (p_type) {
        case AssetType::TEXTURE: return "texture";
        case AssetType::MESH: return "mesh";
        case AssetType::MATERIAL: return "material";
        case AssetType::ANIMATION: return "animation";
        case AssetType::SCENE: return "world";
        case AssetType::TERRAIN: return "terrain";
        case AssetType::TEMPLATE: return "template";
        case AssetType::LOCOMOTION: return "locomotion";
        case AssetType::TERRAIN_SOURCE: return "terrain_source";
        default: return "None";
    }
}

struct AssetInfo
{
    uint32_t version = 0;
    Guid guid{};
    AssetType type = AssetType::NONE;
    bool valid() const { return version != 0 && type != AssetType::NONE; }
};

inline constexpr uint32_t BCON_MAGIC = uint32_t('B') | (uint32_t('C') << 8) | (uint32_t('O') << 16) | (uint32_t('N') << 24);

struct AssetHeader
{
    uint32_t magic;
    uint32_t version;
    Guid guid;
    AssetType type;
    uint32_t payload_size;
};
static_assert(sizeof(Guid) == 8, "header assumes 8-byte Guid");
static_assert(sizeof(AssetHeader) == 24, "AssetHeader layout changed");

AssetInfo read_asset_info(const std::filesystem::path& p_path);
bool read_asset_header(const std::filesystem::path& p_path, AssetHeader& r_header);
bool asset_version_supported(AssetType p_type, uint32_t p_version);
bool write_cooked_asset(const std::filesystem::path& p_path, AssetType p_type, Guid p_guid, const void* p_payload, size_t p_size);
bool read_cooked_asset(const std::filesystem::path& p_path, AssetType p_type, AssetHeader& r_header, std::vector<uint8_t>& r_payload);

}
