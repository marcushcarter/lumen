#ifndef GI_CACHE_GLSL
#define GI_CACHE_GLSL

#include "common/gbuffer.glsl"

layout(buffer_reference, scalar) buffer GiCacheBuffer {
    uint data[];
};

const uint GI_CACHE_CAPACITY = 262144u;
const uint GI_CACHE_PROBES = 8u;
const uint GI_CACHE_STRIDE = 14u;
const uint GI_CACHE_ENTRIES = GI_CACHE_CAPACITY;
const uint GI_CACHE_NONE = 0xFFFFFFFFu;
const uint GI_CACHE_ACCUM_R = 0u;
const uint GI_CACHE_ACCUM_G = 1u;
const uint GI_CACHE_ACCUM_B = 2u;
const uint GI_CACHE_ACCUM_COUNT = 3u;
const uint GI_CACHE_VALUE_R = 4u;
const uint GI_CACHE_VALUE_G = 5u;
const uint GI_CACHE_VALUE_B = 6u;
const uint GI_CACHE_VALUE_SAMPLES = 7u;
const uint GI_CACHE_LAST_FRAME = 8u;
const uint GI_CACHE_FRAME_COUNT = 9u;
const uint GI_CACHE_POSITION_X = 10u;
const uint GI_CACHE_POSITION_Y = 11u;
const uint GI_CACHE_POSITION_Z = 12u;
const uint GI_CACHE_NORMAL = 13u;
const float GI_CACHE_RADIANCE_SCALE = 256.0;
const float GI_CACHE_RADIANCE_MAX = 16.0;
const float GI_CACHE_CELL_BASE = 0.1;
const float GI_CACHE_CELL_DISTANCE = 0.04;
const int GI_CACHE_LEVELS = 16;

uint gi_cache_mix(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

uint gi_cache_entry(uint p_slot, uint p_word) {
    return GI_CACHE_CAPACITY + p_slot * GI_CACHE_STRIDE + p_word;
}

int gi_cache_level(vec3 p_position, vec3 p_eye) {
    const float size = max(distance(p_position, p_eye) * GI_CACHE_CELL_DISTANCE, GI_CACHE_CELL_BASE);
    return clamp(int(ceil(log2(size / GI_CACHE_CELL_BASE))), 0, GI_CACHE_LEVELS - 1);
}

uint gi_cache_axis(vec3 p_n) {
    const vec3 a = abs(p_n);
    if (a.x >= a.y && a.x >= a.z) return p_n.x >= 0.0 ? 0u : 1u;
    if (a.y >= a.z) return p_n.y >= 0.0 ? 2u : 3u;
    return p_n.z >= 0.0 ? 4u : 5u;
}

uvec2 gi_cache_key_cell(ivec3 p_cell, int p_level, uint p_axis) {
    const uvec3 c = uvec3(p_cell);
    const uint tag = uint(p_level) * 8u + p_axis;
    const uint h = gi_cache_mix(gi_cache_mix(gi_cache_mix(c.x + 0x9e3779b9u) ^ c.y) ^ c.z) ^ gi_cache_mix(tag);
    const uint check = gi_cache_mix(h ^ (c.x * 73856093u) ^ (c.y * 19349663u) ^ (c.z * 83492791u) ^ (tag * 2654435761u)) | 1u;
    return uvec2(h, check);
}

float gi_cache_cell_size(int p_level) {
    return GI_CACHE_CELL_BASE * exp2(float(p_level));
}

uvec2 gi_cache_key(vec3 p_position, vec3 p_normal, vec3 p_eye) {
    const int level = gi_cache_level(p_position, p_eye);
    return gi_cache_key_cell(ivec3(floor(p_position / gi_cache_cell_size(level))), level, gi_cache_axis(p_normal));
}

uint gi_cache_find(GiCacheBuffer p_cache, uvec2 p_key) {
    for (uint i = 0u; i < GI_CACHE_PROBES; i++) {
        const uint slot = (p_key.x + i) & (GI_CACHE_CAPACITY - 1u);
        if (p_cache.data[slot] == p_key.y) return slot;
    }
    return GI_CACHE_NONE;
}

uint gi_cache_claim(GiCacheBuffer p_cache, uvec2 p_key, vec3 p_position, vec3 p_normal) {
    const uint found = gi_cache_find(p_cache, p_key);
    if (found != GI_CACHE_NONE) return found;
    for (uint i = 0u; i < GI_CACHE_PROBES; i++) {
        const uint slot = (p_key.x + i) & (GI_CACHE_CAPACITY - 1u);
        const uint prev = atomicCompSwap(p_cache.data[slot], 0u, p_key.y);
        if (prev == 0u) {
            p_cache.data[gi_cache_entry(slot, GI_CACHE_POSITION_X)] = floatBitsToUint(p_position.x);
            p_cache.data[gi_cache_entry(slot, GI_CACHE_POSITION_Y)] = floatBitsToUint(p_position.y);
            p_cache.data[gi_cache_entry(slot, GI_CACHE_POSITION_Z)] = floatBitsToUint(p_position.z);
            p_cache.data[gi_cache_entry(slot, GI_CACHE_NORMAL)] = packUnorm2x16(gbuffer_encode_normal(p_normal));
        }
        if (prev == 0u || prev == p_key.y) return slot;
    }
    return GI_CACHE_NONE;
}

void gi_cache_accumulate(GiCacheBuffer p_cache, uint p_slot, vec3 p_radiance) {
    const uvec3 q = uvec3(clamp(p_radiance, vec3(0.0), vec3(GI_CACHE_RADIANCE_MAX)) * GI_CACHE_RADIANCE_SCALE + 0.5);
    atomicAdd(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_ACCUM_R)], q.r);
    atomicAdd(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_ACCUM_G)], q.g);
    atomicAdd(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_ACCUM_B)], q.b);
    atomicAdd(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_ACCUM_COUNT)], 1u);
}

void gi_cache_insert(GiCacheBuffer p_cache, vec3 p_position, vec3 p_normal, vec3 p_eye, vec3 p_radiance, uint p_frame) {
    const uint slot = gi_cache_claim(p_cache, gi_cache_key(p_position, p_normal, p_eye), p_position, p_normal);
    if (slot == GI_CACHE_NONE) return;
    gi_cache_accumulate(p_cache, slot, p_radiance);
    p_cache.data[gi_cache_entry(slot, GI_CACHE_LAST_FRAME)] = p_frame;
}

vec3 gi_cache_normal(GiCacheBuffer p_cache, uint p_slot) {
    return gbuffer_decode_normal(unpackUnorm2x16(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_NORMAL)]));
}

vec3 gi_cache_position(GiCacheBuffer p_cache, uint p_slot) {
    return vec3(uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_POSITION_X)]), uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_POSITION_Y)]), uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_POSITION_Z)]));
}

vec4 gi_cache_value(GiCacheBuffer p_cache, uint p_slot) {
    return vec4(uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_VALUE_R)]), uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_VALUE_G)]), uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_VALUE_B)]), uintBitsToFloat(p_cache.data[gi_cache_entry(p_slot, GI_CACHE_VALUE_SAMPLES)]));
}

bool gi_cache_lookup(GiCacheBuffer p_cache, vec3 p_position, vec3 p_normal, vec3 p_eye, out vec4 r_value) {
    r_value = vec4(0.0);
    const uint slot = gi_cache_find(p_cache, gi_cache_key(p_position, p_normal, p_eye));
    if (slot == GI_CACHE_NONE) return false;
    r_value = gi_cache_value(p_cache, slot);
    return r_value.a > 0.0;
}

bool gi_cache_lookup_smooth(GiCacheBuffer p_cache, vec3 p_position, vec3 p_normal, vec3 p_eye, bool p_seed, uint p_frame, out vec4 r_value) {
    r_value = vec4(0.0);
    const int level = gi_cache_level(p_position, p_eye);
    const uint axis = gi_cache_axis(p_normal);
    const float size = gi_cache_cell_size(level);
    const ivec3 home = ivec3(floor(p_position / size));
    if (p_seed) {
        const uint slot = gi_cache_claim(p_cache, gi_cache_key_cell(home, level, axis), p_position, p_normal);
        if (slot != GI_CACHE_NONE) p_cache.data[gi_cache_entry(slot, GI_CACHE_LAST_FRAME)] = p_frame;
    }
    const uint major = axis >> 1u;
    const uint ua = major == 0u ? 1u : 0u;
    const uint va = major == 2u ? 1u : 2u;
    const vec3 c = p_position / size - 0.5;
    const vec2 base = floor(vec2(c[ua], c[va]));
    const vec2 f = vec2(c[ua], c[va]) - base;
    float wsum = 0.0;
    vec3 sum = vec3(0.0);
    float samples = 0.0;
    for (uint i = 0u; i < 4u; i++) {
        const uvec2 o = uvec2(i & 1u, i >> 1u);
        ivec3 cell = home;
        cell[ua] = int(base.x) + int(o.x);
        cell[va] = int(base.y) + int(o.y);
        const uint slot = gi_cache_find(p_cache, gi_cache_key_cell(cell, level, axis));
        if (slot == GI_CACHE_NONE) continue;
        const vec4 v = gi_cache_value(p_cache, slot);
        if (v.a <= 0.0) continue;
        const float w = (o.x == 1u ? f.x : 1.0 - f.x) * (o.y == 1u ? f.y : 1.0 - f.y);
        sum += v.rgb * w;
        samples += v.a * w;
        wsum += w;
    }
    if (wsum <= 1e-4) return false;
    r_value = vec4(sum / wsum, samples / wsum);
    return true;
}

bool gi_cache_lookup_seed(GiCacheBuffer p_cache, vec3 p_position, vec3 p_normal, vec3 p_eye, uint p_frame, out vec4 r_value) {
    r_value = vec4(0.0);
    const uint slot = gi_cache_claim(p_cache, gi_cache_key(p_position, p_normal, p_eye), p_position, p_normal);
    if (slot == GI_CACHE_NONE) return false;
    p_cache.data[gi_cache_entry(slot, GI_CACHE_LAST_FRAME)] = p_frame;
    r_value = gi_cache_value(p_cache, slot);
    return r_value.a > 0.0;
}

#endif
