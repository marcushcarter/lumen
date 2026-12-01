#ifndef RT_REFLECT_COMMON_GLSL
#define RT_REFLECT_COMMON_GLSL

const float RF_ROUGH_MAX = 0.5;
const float RF_DIELECTRIC_ROUGH = 0.2;
const float RF_FADE = 0.75;
const float RF_NONE = -1.0;
const uint RF_TILE = 8u;

float rf_weight(float p_roughness, float p_metallic) {
    const float limit = p_metallic > 0.0 ? RF_ROUGH_MAX : RF_DIELECTRIC_ROUGH;
    return 1.0 - smoothstep(limit * RF_FADE, limit, p_roughness);
}

float rf_guide_pack(uint p_cell, float p_roughness) {
    return float(p_cell) + clamp(p_roughness, 0.0, 0.99);
}

bool rf_guide_traced(float p_w) {
    return p_w >= 0.0;
}

float rf_guide_roughness(float p_w) {
    return fract(p_w);
}

ivec2 rf_guide_pixel(ivec2 p_h, float p_w, ivec2 p_full) {
    const uint cell = uint(p_w) & 3u;
    return min(p_h * 2 + ivec2(cell & 1u, cell >> 1u), p_full - 1);
}

#ifdef RF_TILES
layout(buffer_reference, scalar) buffer RfTileBuffer {
    uvec4 args;
    uint tiles[];
};

layout(buffer_reference, scalar) buffer RfRayBuffer {
    uvec4 args;
    uint count;
    uint stride;
    uint phase;
    uint _pad;
    uint rays[];
};

uint rf_pack(ivec2 p_h) {
    return uint(p_h.x) | (uint(p_h.y) << 16u);
}

ivec2 rf_unpack(uint p_packed) {
    return ivec2(uvec2(p_packed & 0xFFFFu, p_packed >> 16u));
}

ivec2 rf_tile_pixel(RfTileBuffer p_tiles) {
    const uint packed = p_tiles.tiles[gl_WorkGroupID.x];
    return ivec2(uvec2(packed & 0xFFFFu, packed >> 16u) * RF_TILE + gl_LocalInvocationID.xy);
}
#endif

#endif
