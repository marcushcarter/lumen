#ifndef SDF_SCENE_VERTEX_GLSL
#define SDF_SCENE_VERTEX_GLSL

const vec3 EMPTY_ALBEDO = vec3(0.5);

struct Vertex {
    vec3 position;
    vec3 normal;
    vec3 base;
    float roughness;
    float metallic;
    float offset;
    vec3 emissive;
};

vec3 material_emission(Material p_m, vec3 p_base) {
    vec3 e = vec3(0.0);
    if (material_has(p_m, MATERIAL_FLAG_EMISSIVE)) {
        e = srgb_to_linear(unpackUnorm4x8(p_m.emissive_color).rgb) * p_m.emissive_intensity;
        if (p_m.emissive_tex != TEXTURE_NONE) e *= textureLod(sampler2D(u_textures[nonuniformEXT(p_m.emissive_tex)], u_samplers[pc.sampler_index]), vec2(0.5), 16.0).rgb;
    }
    if (material_model(p_m) == MODEL_UNLIT) e += p_base;
    return e;
}

void resolve_material(uint p_item, inout Vertex r_x) {
    r_x.base = EMPTY_ALBEDO;
    r_x.roughness = 1.0;
    r_x.metallic = 0.0;
    r_x.emissive = vec3(0.0);
    if (p_item == GSDF_TERRAIN) {
        r_x.base = GSDF_TERRAIN_ALBEDO;
        return;
    }
    if (p_item >= pc.info.item_count) return;
    SdfItem it = pc.info.items.data[p_item];
    uint slot = it.kind == GSDF_ITEM_MESH ? 0u : findLSB(max(it.slots, 1u));
    if (it.kind == GSDF_ITEM_MESH) {
        const vec3 g = clamp(round((item_local(p_item, r_x.position) - it.origin) / it.voxel), vec3(0.0), vec3(it.dims) - 1.0);
        slot = mesh_sdf_voxel(it.data, it.dims, uvec3(g)) >> 8u;
    }
    const Material m = pc.geometry.materials.data[slot_material(geometry_slot_entry(pc.geometry, it.slot_base, slot))];
    vec3 base = srgb_to_linear(unpackUnorm4x8(m.color).rgb) * srgb_to_linear(unpackUnorm4x8(it.tint).rgb);
    if (m.base_tex != TEXTURE_NONE) base *= textureLod(sampler2D(u_textures[nonuniformEXT(m.base_tex)], u_samplers[pc.sampler_index]), vec2(0.5), 16.0).rgb;
    r_x.base = base;
    r_x.roughness = material_roughness(m);
    r_x.metallic = material_metallic(m);
    r_x.emissive = material_emission(m, base);
    if (material_model(m) == MODEL_UNLIT) r_x.base = vec3(0.0);
    if (it.kind == GSDF_ITEM_MESH) return;
    uint rest = it.slots & ~(1u << slot);
    while (rest != 0u) {
        const uint s = findLSB(rest);
        rest &= rest - 1u;
        const Material e = pc.geometry.materials.data[slot_material(geometry_slot_entry(pc.geometry, it.slot_base, s))];
        if (!material_has(e, MATERIAL_FLAG_EMISSIVE) && material_model(e) != MODEL_UNLIT) continue;
        const vec3 glow = material_emission(e, srgb_to_linear(unpackUnorm4x8(e.color).rgb) * srgb_to_linear(unpackUnorm4x8(it.tint).rgb));
        if (dot(glow, vec3(0.2126, 0.7152, 0.0722)) > dot(r_x.emissive, vec3(0.2126, 0.7152, 0.0722))) r_x.emissive = glow;
    }
}

bool trace_vertex(vec3 p_origin, vec3 p_dir, float p_tmax, float p_near_max, uint p_near_steps, uint p_global_steps, float p_cone, out Vertex r_x) {
    SceneHit hit;
    if (!scene_trace_ex(p_origin, p_dir, p_tmax, p_near_max, p_near_steps, p_global_steps, p_cone, hit)) return false;
    r_x.position = hit.position;
    r_x.normal = hit.normal;
    r_x.offset = hit.offset;
    resolve_material(hit.item, r_x);
    return true;
}

#endif
