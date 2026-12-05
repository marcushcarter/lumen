#include <core/rendering/resources/material_cache.h>
#include <core/rendering/resources/texture_cache.h>

namespace lumen {

using Buffer = drivers::DeviceDriverVulkan::Buffer;

Error MaterialCache::initialize(drivers::DeviceDriverVulkan& r_dd, uint32_t p_frame_count)
{
    using enum Error;
    dd = &r_dd;
    frame_count = p_frame_count ? p_frame_count : 1;
    slot_buffers.resize(frame_count);
    _uploaded_version.assign(frame_count, UINT64_MAX);
    materials.assign(1, default_material());
    bins.assign(1, (uint8_t)RASTER_BIN_OPAQUE);
    return _grow(INITIAL_CAPACITY);
}

void MaterialCache::shutdown()
{
    for (Buffer& b : slot_buffers) dd->buffer_free(b);
    for (Retired& r : _retired) dd->buffer_free(r.buffer);
    slot_buffers.clear();
    _retired.clear();
    _uploaded_version.clear();
    by_guid.clear();
    materials.clear();
    bins.clear();
    free_slots.clear();
    capacity = 0;
}

void MaterialCache::begin_frame(uint64_t p_frame_number)
{
    frame_number = p_frame_number;
    for (size_t i = 0; i < _retired.size();) {
        if (frame_number >= _retired[i].frame + frame_count) {
            dd->buffer_free(_retired[i].buffer);
            _retired[i] = std::move(_retired.back());
            _retired.pop_back();
        } else {
            ++i;
        }
    }
}

Error MaterialCache::load(const std::filesystem::path& p_path)
{
    using enum Error;
    LMaterial m;
    if (m.load(p_path) != OK) return FAILED;
    return set(m);
}

void MaterialCache::unload(Guid p_guid)
{
    auto it = by_guid.find(p_guid);
    if (it == by_guid.end()) return;
    free_slots.push_back(it->second.index);
    _set_bin(it->second.index, (uint8_t)RASTER_BIN_OPAQUE);
    by_guid.erase(it);
    layout_version++;
    content_version++;
}

Error MaterialCache::set(const LMaterial& p_material)
{
    using enum Error;
    const LMaterial& m = p_material;
    if (!m.guid.valid()) return FAILED;

    auto it = by_guid.find(m.guid);
    if (it != by_guid.end()) {
        it->second.material = m;
        _set_bin(it->second.index, _bin(m));
    } else {
        uint32_t index;
        if (!free_slots.empty()) {
            index = free_slots.back();
            free_slots.pop_back();
        } else {
            index = (uint32_t)materials.size();
            materials.push_back(default_material());
            bins.push_back((uint8_t)RASTER_BIN_OPAQUE);
        }
        by_guid.emplace(m.guid, Entry{ m, index });
        _set_bin(index, _bin(m));
        layout_version++;
    }
    content_version++;
    return OK;
}

void MaterialCache::clear()
{
    by_guid.clear();
    free_slots.clear();
    materials.assign(1, default_material());
    bins.assign(1, (uint8_t)RASTER_BIN_OPAQUE);
    bin_version++;
    layout_version++;
    content_version++;
}

GPUMaterial MaterialCache::_build(const LMaterial& p_material, const TextureCache& p_textures)
{
    const LMaterial& m = p_material;
    const auto tex = [&](Guid p_guid) { return p_guid.valid() ? p_textures.bindless_of(p_guid) : TEXTURE_NONE; };
    const auto color = [](const vec3& p_c) { return instance_tint(vec4(p_c, 1.0f)); };

    GPUMaterial g = default_material();
    g.mask_tex = tex(m.mask_texture);
    g.alpha_cutoff = m.alpha_cutoff;
    g.color = color(m.color);
    g.base_tex = tex(m.base_color_texture);
    g.normal_tex = tex(m.normal_texture);
    g.normal_scale = m.normal_scale;
    g.surface = material_surface(m.roughness, m.metallic, m.ao_strength);
    g.roughness_tex = tex(m.roughness_texture);
    g.metallic_tex = tex(m.metallic_texture);
    g.ao_tex = m.ao_strength > 0.0f ? tex(m.ao_texture) : TEXTURE_NONE;
    const bool emissive = m.emissive_intensity > 0.0f && glm::max(m.emissive_color.x, glm::max(m.emissive_color.y, m.emissive_color.z)) > 0.0f;
    g.emissive_tex = emissive ? tex(m.emissive_texture) : TEXTURE_NONE;
    g.emissive_color = color(m.emissive_color);
    g.emissive_intensity = emissive ? m.emissive_intensity : 0.0f;

    if (m.shading_model == ShadingModel::UNLIT) {
        g.normal_tex = TEXTURE_NONE;
        g.roughness_tex = TEXTURE_NONE;
        g.metallic_tex = TEXTURE_NONE;
        g.ao_tex = TEXTURE_NONE;
    }

    const bool uv = g.base_tex != TEXTURE_NONE || g.normal_tex != TEXTURE_NONE || g.roughness_tex != TEXTURE_NONE || g.metallic_tex != TEXTURE_NONE || g.ao_tex != TEXTURE_NONE || g.emissive_tex != TEXTURE_NONE;
    g.flags = ((uint32_t)m.shading_model & MATERIAL_MODEL_MASK)
            | ((uint32_t)m.alpha_mode << MATERIAL_ALPHA_SHIFT)
            | (m.two_sided ? MATERIAL_FLAG_TWO_SIDED : 0u)
            | ((uint32_t)m.mask_channel << MATERIAL_MASK_CHANNEL_SHIFT)
            | ((uint32_t)m.roughness_channel << MATERIAL_ROUGHNESS_CHANNEL_SHIFT)
            | ((uint32_t)m.metallic_channel << MATERIAL_METALLIC_CHANNEL_SHIFT)
            | ((uint32_t)m.ao_channel << MATERIAL_AO_CHANNEL_SHIFT)
            | (uv ? MATERIAL_FLAG_UV : 0u)
            | (emissive ? MATERIAL_FLAG_EMISSIVE : 0u);
    return g;
}

uint8_t MaterialCache::_bin(const LMaterial& p_material)
{
    const bool masked = p_material.alpha_mode == AlphaMode::MASKED && p_material.mask_texture.valid();
    return (uint8_t)((masked ? RASTER_BIN_MASKED : 0u) | (p_material.two_sided ? RASTER_BIN_TWO_SIDED : 0u));
}

void MaterialCache::_set_bin(uint32_t p_index, uint8_t p_bin)
{
    if (p_index >= bins.size() || bins[p_index] == p_bin) return;
    bins[p_index] = p_bin;
    bin_version++;
}

Error MaterialCache::_grow(uint32_t p_capacity)
{
    using enum Error;
    for (Buffer& b : slot_buffers) {
        if (b.buffer) _retired.push_back({ frame_number, std::move(b) });
        b = dd->buffer_create({ .size = (VkDeviceSize)p_capacity * sizeof(GPUMaterial), .usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, .device_local = false, .host_visible = true, .pool = dd->bar_pool(), .name = "materials" });
        LUMEN_ERR_FAIL_COND_V_MSG(!b.buffer, FAILED, "MaterialCache: material buffer allocation failed.");
    }
    capacity = p_capacity;
    _uploaded_version.assign(slot_buffers.size(), UINT64_MAX);
    return OK;
}

void MaterialCache::resolve(const TextureCache& p_textures)
{
    if (_built_content == content_version && _built_textures == p_textures.version) return;

    materials[MATERIAL_DEFAULT] = default_material();
    for (uint32_t i : free_slots) materials[i] = default_material();
    for (const auto& [guid, entry] : by_guid) materials[entry.index] = _build(entry.material, p_textures);

    _built_content = content_version;
    _built_textures = p_textures.version;
    version++;
}

void MaterialCache::upload(uint32_t p_frame)
{
    if (p_frame >= slot_buffers.size()) return;
    if (materials.size() > capacity) {
        uint32_t next = capacity ? capacity : INITIAL_CAPACITY;
        while (next < materials.size()) next *= 2;
        if (_grow(next) != Error::OK) return;
    }
    if (_uploaded_version[p_frame] == version) return;

    Buffer& b = slot_buffers[p_frame];
    const VkDeviceSize bytes = (VkDeviceSize)materials.size() * sizeof(GPUMaterial);
    dd->buffer_update(b, materials.data(), bytes);
    dd->buffer_flush(b, 0, bytes);
    _uploaded_version[p_frame] = version;
}

GPUMaterial MaterialCache::default_material()
{
    GPUMaterial g{};
    g.flags = 0u;
    g.mask_tex = TEXTURE_NONE;
    g.alpha_cutoff = 0.5f;
    g.color = 0xFFFFFFFFu;
    g.base_tex = TEXTURE_NONE;
    g.normal_tex = TEXTURE_NONE;
    g.surface = material_surface(0.5f, 0.0f, 1.0f);
    g.roughness_tex = TEXTURE_NONE;
    g.metallic_tex = TEXTURE_NONE;
    g.ao_tex = TEXTURE_NONE;
    g.emissive_tex = TEXTURE_NONE;
    g.emissive_color = 0xFFFFFFFFu;
    g.emissive_intensity = 0.0f;
    g.normal_scale = 1.0f;
    return g;
}

}
