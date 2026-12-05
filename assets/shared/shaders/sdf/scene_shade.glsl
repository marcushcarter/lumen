#ifndef SDF_SCENE_SHADE_GLSL
#define SDF_SCENE_SHADE_GLSL

const vec3 EMPTY_ALBEDO = vec3(0.5);
const uint CASCADE_MAX_PLANES = 16u;
const float CASCADE_PLANE_SLACK = 0.05;
const float CASCADE_EDGE = 0.02;

struct Vertex {
    vec3 position;
    vec3 normal;
    vec3 base;
    float roughness;
    float metallic;
    float offset;
    vec3 emissive;
};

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
    uint slot = 0u;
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
    if (material_has(m, MATERIAL_FLAG_EMISSIVE)) {
        r_x.emissive = srgb_to_linear(unpackUnorm4x8(m.emissive_color).rgb) * m.emissive_intensity;
        if (m.emissive_tex != TEXTURE_NONE) r_x.emissive *= textureLod(sampler2D(u_textures[nonuniformEXT(m.emissive_tex)], u_samplers[pc.sampler_index]), vec2(0.5), 16.0).rgb;
    }
    if (material_model(m) == MODEL_UNLIT) {
        r_x.emissive += base;
        r_x.base = vec3(0.0);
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

bool cascade_inside(uint p_cascade, vec3 p_world) {
    const uint count = pc.direct_light.cascade_plane_count[p_cascade];
    const uint base = p_cascade * CASCADE_MAX_PLANES;
    for (uint i = 0u; i < count; i++) {
        const vec4 plane = pc.direct_light.cascade_planes[base + i];
        if (dot(plane.xyz, p_world) + plane.w < CASCADE_PLANE_SLACK) return false;
    }
    return true;
}

bool cascade_receiver(uint p_cascade, vec3 p_s, float p_bias) {
    if (all(equal(uvec2(pc.receivers), uvec2(0u)))) return true;
    const uvec2 g = min(uvec2((p_s.xy * 0.5 + 0.5) * float(SUN_RECEIVER_SIZE)), uvec2(SUN_RECEIVER_SIZE - 1u));
    const uint deepest = pc.receivers.data[p_cascade * SUN_RECEIVER_CELLS + g.y * SUN_RECEIVER_SIZE + g.x];
    return deepest != 0u && p_s.z <= uintBitsToFloat(deepest) + p_bias;
}

bool bounce_shadow_map(vec3 p_world, vec3 p_n, out float r_lit) {
    r_lit = 1.0;
    for (uint c = 0u; c < CASCADE_COUNT; c++) {
        const uint index = pc.cascade_index[c];
        const vec4 params = pc.direct_light.cascade_params[c];
        if (index == SHADOW_MAP_NONE || params.z == 0.0) continue;
        const vec3 s = (pc.direct_light.cascade_view_proj[c] * vec4(p_world + p_n * params.x, 1.0)).xyz;
        if (max(abs(s.x), abs(s.y)) >= 1.0 - CASCADE_EDGE || s.z >= 1.0 || s.z <= 0.0) continue;
        if (!cascade_inside(c, p_world) || !cascade_receiver(c, s, 2.0 * params.y)) continue;
        const float bias = c == 0u ? params.y : params.y * WIDE_BIAS_SCALE;
        r_lit = c == 0u ? shadow_pcf(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - bias) : shadow_pcf_wide(index, s.xy * 0.5 + 0.5, max(s.z, 0.0) - bias);
        return true;
    }
    return false;
}

#endif
