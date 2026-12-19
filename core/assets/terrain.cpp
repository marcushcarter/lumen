#include <core/assets/terrain.h>
#include <core/assets/asset_common.h>
#include <core/io/file_io.h>
#include <cstring>
#include <fstream>

namespace hh {

Error TerrainBase::load(const std::filesystem::path& p_path)
{
    using enum Error;
    std::ifstream in(p_path, std::ios::binary);
    if (!in) return FAILED;
    AssetHeader ah{};
    TerrainBaseHeader bh{};
    in.read(reinterpret_cast<char*>(&ah), sizeof(ah));
    in.read(reinterpret_cast<char*>(&bh), sizeof(bh));
    if (!in || ah.magic != BCON_MAGIC || ah.type != AssetType::TERRAIN_SOURCE || !asset_version_supported(ah.type, ah.version)) return FAILED;
    if (bh.format_version != TERRAIN_BASE_FORMAT_VERSION || bh.width < 2 || bh.height < 2) return FAILED;
    const size_t count = (size_t)bh.width * bh.height;
    if (ah.payload_size != sizeof(bh) + count * sizeof(uint16_t)) return FAILED;
    std::vector<uint16_t> data(count);
    in.read(reinterpret_cast<char*>(data.data()), (std::streamsize)(count * sizeof(uint16_t)));
    if (!in) return FAILED;
    width = bh.width;
    height = bh.height;
    bits = bh.bits;
    samples = std::move(data);
    return OK;
}

Error TerrainBase::save(const std::filesystem::path& p_path, Guid p_owner) const
{
    using enum Error;
    if (!valid()) return FAILED;
    const size_t sample_bytes = samples.size() * sizeof(uint16_t);
    const uint64_t payload = sizeof(TerrainBaseHeader) + (uint64_t)sample_bytes;
    if (payload > UINT32_MAX) return FAILED;
    std::vector<uint8_t> bytes(sizeof(AssetHeader) + (size_t)payload);
    AssetHeader ah{};
    ah.magic = BCON_MAGIC;
    ah.version = ASSET_VERSION;
    ah.guid = p_owner;
    ah.type = AssetType::TERRAIN_SOURCE;
    ah.payload_size = (uint32_t)payload;
    const TerrainBaseHeader bh{ TERRAIN_BASE_FORMAT_VERSION, width, height, bits };
    std::memcpy(bytes.data(), &ah, sizeof(ah));
    std::memcpy(bytes.data() + sizeof(ah), &bh, sizeof(bh));
    std::memcpy(bytes.data() + sizeof(ah) + sizeof(bh), samples.data(), sample_bytes);
    std::error_code ec;
    std::filesystem::create_directories(p_path.parent_path(), ec);
    return write_file_atomic(p_path, bytes.data(), bytes.size()) ? OK : FAILED;
}

}
