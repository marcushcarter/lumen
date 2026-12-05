#include <core/assets/lmaterial.h>
#include <core/assets/asset_common.h>
#include <core/io/file_io.h>
#include <toml++/toml.hpp>
#include <cstring>
#include <sstream>
#include <string>

namespace lumen {

const char* alpha_mode_name(AlphaMode p_mode)
{
    switch (p_mode) {
        case AlphaMode::NONE: return "Opaque";
        case AlphaMode::MASKED: return "Masked";
        case AlphaMode::BLEND: return "Transparent";
    }
    return "Opaque";
}

AlphaMode alpha_mode_from_name(const std::string& p_name, AlphaMode p_fallback)
{
    if (p_name == "Opaque") return AlphaMode::NONE;
    if (p_name == "Masked") return AlphaMode::MASKED;
    if (p_name == "Transparent") return AlphaMode::BLEND;
    return p_fallback;
}

const char* shading_model_name(ShadingModel p_model)
{
    switch (p_model) {
        case ShadingModel::DEFAULT_LIT: return "Default Lit";
        case ShadingModel::UNLIT: return "Unlit";
        case ShadingModel::COUNT: break;
    }
    return "Default Lit";
}

ShadingModel shading_model_from_name(const std::string& p_name, ShadingModel p_fallback)
{
    for (uint8_t i = 0; i < (uint8_t)ShadingModel::COUNT; ++i) {
        if (p_name == shading_model_name((ShadingModel)i)) return (ShadingModel)i;
    }
    return p_fallback;
}

namespace {

struct Reader
{
    toml::node_view<const toml::node> section;

    void operator()(const char* p_key, float& r_v) { r_v = (float)section[p_key].value_or((double)r_v); }
    void operator()(const char* p_key, bool& r_v) { r_v = section[p_key].value_or(r_v); }
    void operator()(const char* p_key, Guid& r_v)
    {
        auto n = section[p_key];
        if (n.as_table()) n = n["texture"];
        r_v = Guid::from_string(n.value_or(std::string{}));
    }
    void operator()(const char* p_key, glm::vec3& r_v)
    {
        if (const toml::array* c = section[p_key].as_array(); c && c->size() == 3) {
            for (size_t i = 0; i < 3; ++i) r_v[(int)i] = (float)(*c)[i].value_or((double)r_v[(int)i]);
        }
    }
    void operator()(const char* p_key, TextureChannel& r_v) { r_v = texture_channel_from_name(section[p_key].value_or(std::string{}), r_v); }
    void operator()(const char* p_key, AlphaMode& r_v) { r_v = alpha_mode_from_name(section[p_key].value_or(std::string{}), r_v); }
    void operator()(const char* p_key, ShadingModel& r_v) { r_v = shading_model_from_name(section[p_key].value_or(std::string{}), r_v); }
};

struct Writer
{
    toml::table& out;

    void operator()(const char* p_key, float p_v) { out.insert_or_assign(p_key, (double)p_v); }
    void operator()(const char* p_key, bool p_v) { out.insert_or_assign(p_key, p_v); }
    void operator()(const char* p_key, Guid p_v) { out.insert_or_assign(p_key, p_v.valid() ? p_v.to_string() : std::string{}); }
    void operator()(const char* p_key, const glm::vec3& p_v) { out.insert_or_assign(p_key, toml::array{ (double)p_v.x, (double)p_v.y, (double)p_v.z }); }
    void operator()(const char* p_key, TextureChannel p_v) { out.insert_or_assign(p_key, texture_channel_name(p_v)); }
    void operator()(const char* p_key, AlphaMode p_v) { out.insert_or_assign(p_key, alpha_mode_name(p_v)); }
    void operator()(const char* p_key, ShadingModel p_v) { out.insert_or_assign(p_key, shading_model_name(p_v)); }
};

template <typename P, typename V>
void _fields(P& m, V&& v)
{
    v("shading_model", m.shading_model);
    v("alpha_mode", m.alpha_mode);
    v("two_sided", m.two_sided);
    v("mask_texture", m.mask_texture);
    v("mask_channel", m.mask_channel);
    v("alpha_cutoff", m.alpha_cutoff);

    v("color", m.color);
    v("base_color_texture", m.base_color_texture);
    v("normal_texture", m.normal_texture);
    v("normal_scale", m.normal_scale);
    v("roughness", m.roughness);
    v("roughness_texture", m.roughness_texture);
    v("roughness_channel", m.roughness_channel);
    v("metallic", m.metallic);
    v("metallic_texture", m.metallic_texture);
    v("metallic_channel", m.metallic_channel);
    v("emissive_color", m.emissive_color);
    v("emissive_texture", m.emissive_texture);
    v("emissive_intensity", m.emissive_intensity);
    v("ao_texture", m.ao_texture);
    v("ao_channel", m.ao_channel);
    v("ao_strength", m.ao_strength);
}

}

Error LMaterial::load(const std::filesystem::path& p_path)
{
    using enum Error;
    toml::table tbl;
    try { tbl = toml::parse_file(p_path.string()); }
    catch (const toml::parse_error&) { return FAILED; }

    const toml::table& t = tbl;
    auto asset = t["asset"];
    if (asset_type_from_u32((uint32_t)asset["type"].value_or<int64_t>(0)) != AssetType::MATERIAL) return FAILED;

    *this = LMaterial{};
    guid = Guid::from_string(asset["guid"].value_or(std::string{}));
    _fields(static_cast<LMaterialParams&>(*this), Reader{ t[asset_type_section(AssetType::MATERIAL)] });

    if (const toml::table* rec = t["import"].as_table()) {
        import.source = (*rec)["source"].value_or(std::string{});
        import.name = (*rec)["name"].value_or(std::string{});
    }
    return OK;
}

Error LMaterial::save(const std::filesystem::path& p_path) const
{
    using enum Error;
    toml::table m;
    _fields(static_cast<const LMaterialParams&>(*this), Writer{ m });
    toml::table tbl {
        { "asset", toml::table{
            { "version", (int64_t)LASSET_VERSION },
            { "guid", guid.to_string() },
            { "type", (int64_t)AssetType::MATERIAL } }},
        { std::string(asset_type_section(AssetType::MATERIAL)), std::move(m) },
    };
    if (!import.source.empty()) {
        tbl.insert_or_assign("import", toml::table{
            { "source", import.source },
            { "name", import.name } });
    }
    std::ostringstream ss;
    ss << tbl;
    return write_file_atomic(p_path, ss.str()) ? OK : FAILED;
}

Error LMaterial::load_cooked(const std::filesystem::path& p_path)
{
    using enum Error;
    LAssetHeader header{};
    std::vector<uint8_t> payload;
    if (!read_cooked_asset(p_path, AssetType::MATERIAL, header, payload) || payload.size() != sizeof(LMaterialParams)) return FAILED;

    LMaterialParams p;
    std::memcpy(&p, payload.data(), sizeof(p));
    if (p.alpha_mode > AlphaMode::BLEND || p.shading_model >= ShadingModel::COUNT) return FAILED;
    for (TextureChannel c : { p.mask_channel, p.roughness_channel, p.metallic_channel, p.ao_channel }) {
        if (c > TextureChannel::A) return FAILED;
    }

    *this = LMaterial{};
    static_cast<LMaterialParams&>(*this) = p;
    guid = header.guid;
    return OK;
}

Error LMaterial::save_cooked(const std::filesystem::path& p_path) const
{
    using enum Error;
    const LMaterialParams& p = *this;
    return write_cooked_asset(p_path, AssetType::MATERIAL, guid, &p, sizeof(p)) ? OK : FAILED;
}

}
