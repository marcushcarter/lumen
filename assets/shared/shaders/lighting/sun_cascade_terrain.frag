#version 460
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

#include "common/direct_light.glsl"
#include "lighting/terrain_trace.glsl"

layout(push_constant, scalar) uniform Push {
    mat4 inv_view_proj;
    DirectLightBuffer light;
    TerrainBuffer terrain;
    uint cascade;
    uint size;
} pc;

void main() {
    const vec2 ndc = gl_FragCoord.xy / float(pc.size) * 2.0 - 1.0;
    const vec4 h = pc.inv_view_proj * vec4(ndc, 0.0, 1.0);
    const vec3 origin = h.xyz / h.w;
    const vec4 params = pc.light.cascade_params[pc.cascade];
    const float range = 1.0 / params.w;
    TerrainBuffer terrain = pc.terrain;
    float t;
    if (!terrain_trace(terrain, origin, normalize(pc.light.direction), range, t)) discard;
    gl_FragDepth = clamp(t * params.w, 0.0, 1.0);
}
