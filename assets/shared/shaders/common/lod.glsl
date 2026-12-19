#ifndef LOD_GLSL
#define LOD_GLSL

#include "common/geometry.glsl"

const float LOD_THRESHOLD_PX = 1.0;
const float LOD_PREFETCH_PX = 0.8;

float lod_sphere_error_px(vec4 s, float err, mat4 model, float scale, vec3 cam, float ppu) {
    vec3 c = (model * vec4(s.xyz, 1.0)).xyz;
    float d = max(length(c - cam) - s.w * scale, 1e-4);
    return err * scale * ppu / d;
}

float lod_error_px(MeshLod p_lod, Mesh p_mesh, mat4 p_model, float p_scale, vec3 p_cam, float p_ppu, float p_density) {
    return p_density > 0.0 ? p_lod.error * p_density : lod_sphere_error_px(p_mesh.bounds_sphere, p_lod.error, p_model, p_scale, p_cam, p_ppu);
}

uint lod_pick(GeometryBuffer p_geo, Mesh p_mesh, mat4 p_model, float p_scale, vec3 p_cam, float p_ppu, float p_density, float p_threshold) {
    uint pick = 0u;
    for (uint l = 1u; l < p_mesh.lod_count; l++) {
        const MeshLod lod = p_geo.lods.data[p_mesh.lod_base + l];
        if (lod_error_px(lod, p_mesh, p_model, p_scale, p_cam, p_ppu, p_density) > p_threshold) break;
        pick = l;
    }
    return pick;
}

uint lod_pick_density(GeometryBuffer p_geo, Mesh p_mesh, float p_density, float p_threshold) {
    return lod_pick(p_geo, p_mesh, mat4(1.0), 1.0, vec3(0.0), 0.0, max(p_density, 1e-20), p_threshold);
}

bool lod_resident(GeometryBuffer p_geo, Mesh p_mesh, uint p_lod) {
    const MeshLod lod = p_geo.lods.data[p_mesh.lod_base + p_lod];
    for (uint p = 0u; p < lod.page_count; p++) {
        if (p_geo.page_resident.data[p_mesh.page_base + lod.page_first + p] == PAGE_ABSENT) return false;
    }
    return true;
}

uint lod_drawable(GeometryBuffer p_geo, Mesh p_mesh, uint p_want) {
    if ((p_mesh.flags & MESH_FLAG_STREAMED) == 0u) return p_want;
    for (uint l = p_want; l + 1u < p_mesh.lod_count; l++) {
        if (lod_resident(p_geo, p_mesh, l)) return l;
    }
    return p_mesh.lod_count - 1u;
}

#endif
