#ifndef SURFEL_ANCHOR_GLSL
#define SURFEL_ANCHOR_GLSL

#include "common/skinning.glsl"
#include "lighting/surfel_common.glsl"

uvec4 surfel_unpack_joints(uvec2 p_joints) {
    return uvec4(p_joints.x & 0xFFFFu, p_joints.x >> 16u, p_joints.y & 0xFFFFu, p_joints.y >> 16u);
}

uvec2 surfel_pack_joints(uvec4 p_joints) {
    return uvec2((p_joints.x & 0xFFFFu) | (p_joints.y << 16u), (p_joints.z & 0xFFFFu) | (p_joints.w << 16u));
}

vec4 surfel_unpack_weights(uint p_weights) {
    const vec4 w = unpackUnorm4x8(p_weights);
    return w / max(w.x + w.y + w.z + w.w, 1e-6);
}

uint surfel_pack_weights(vec4 p_weights) {
    const uint packed = packUnorm4x8(p_weights / max(p_weights.x + p_weights.y + p_weights.z + p_weights.w, 1e-6));
    return packed == 0u ? 1u : packed;
}

bool surfel_world(CameraBuffer p_camera, InstanceBuffer p_instances, TransformBuffer p_transforms, SurfelEntityBuffer p_entities, SurfelAnchor p_a, out vec3 r_position, out vec3 r_normal) {
    r_position = p_a.position;
    r_normal = p_a.normal;
    if (p_a.entity == SURFEL_WORLD) return true;
    if (p_a.entity >= p_entities.count) return false;
    const uint index = p_entities.data[p_a.entity];
    if (index == SURFEL_NONE) return false;
    const Instance inst = p_instances.data[index];
    if (inst.mesh_id != p_a.mesh) return false;
    vec3 lp = p_a.position;
    vec3 ln = p_a.normal;
    if (p_a.weights != 0u) {
        if (inst.skin_id == SKIN_NONE) return false;
        const uint base = skin_view_base(p_camera.skins.data[inst.skin_id]);
        const SkinRows s = skin_blend(p_camera, base, surfel_unpack_joints(p_a.joints), surfel_unpack_weights(p_a.weights), SKIN_CURR);
        lp = skin_point(s, lp);
        ln = skin_direction(s, ln);
    }
    const mat4 m = p_transforms.data[inst.transform_id].curr_mtx;
    r_position = (m * vec4(lp, 1.0)).xyz;
    r_normal = surfel_cofactor_normal(mat3(m), ln);
    return true;
}

#endif
