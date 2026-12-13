#include "common/camera.glsl"

layout(set = 0, binding = 0) uniform texture2D u_textures[];
layout(set = 0, binding = 1, rgba16f) uniform writeonly image2D u_storage_rgba16f[];

#include "lighting/ss_common.glsl"

layout(local_size_x = 8, local_size_y = 8) in;

layout(push_constant, scalar) uniform Push {
    CameraBuffer camera;
    uint depth_index;
    uint normal_index;
    uint surface_index;
    uint out_slot;
    uint frame;
    ivec2 full_size;
    ivec2 half_size;
} pc;

const uint CELL_ORDER[4] = uint[4](0u, 3u, 1u, 2u);

void main() {
    const ivec2 h = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(h, pc.half_size))) return;
    uint cell = CELL_ORDER[0];
    ivec2 p = min(h * SS_SCALE + ivec2(cell & 1u, cell >> 1u) * (SS_SCALE - 1), pc.full_size - 1);
    float raw = texelFetch(u_textures[pc.depth_index], p, 0).r;
    for (uint i = 1u; i < 4u && raw == 0.0; i++) {
        const uint c = CELL_ORDER[i];
        const ivec2 q = min(h * SS_SCALE + ivec2(c & 1u, c >> 1u) * (SS_SCALE - 1), pc.full_size - 1);
        const float r = texelFetch(u_textures[pc.depth_index], q, 0).r;
        if (r != 0.0) {
            cell = c;
            p = q;
            raw = r;
        }
    }
    if (raw == 0.0) {
        imageStore(u_storage_rgba16f[pc.out_slot], h, vec4(SS_DEPTH_SKY, 0.5, 0.5, 0.0));
        return;
    }
    const vec2 normal = texelFetch(u_textures[pc.normal_index], p, 0).rg;
    const float roughness = pc.surface_index != SS_NONE ? texelFetch(u_textures[pc.surface_index], p, 0).r : 1.0;
    imageStore(u_storage_rgba16f[pc.out_slot], h, vec4(ss_linear_depth(raw, pc.camera.near_z, pc.camera.far_z), normal, ss_guide_pack(cell, roughness)));
}
