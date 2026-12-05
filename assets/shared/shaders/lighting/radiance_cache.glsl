#ifndef RADIANCE_CACHE_GLSL
#define RADIANCE_CACHE_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint RC_NONE = 0xFFFFFFFFu;
const uint RC_PROBES = 8u;
const float RC_LEVEL_MAX = 10.0;
const float RC_ACCUM_SCALE = 256.0;
const float RC_SLOW_SAMPLES = 128.0;
const float RC_FAST_SAMPLES = 24.0;
const uint RC_FEED_LEVELS = 4u;
const uint RC_TOUCH_LEVELS = 5u;
const float RC_FADE_SAMPLES = 16.0;
const float RC_FADE_DONE = 0.01;
const uint RC_CELL_GROUP = 64u;

struct RcEntry {
    vec3 slow;
    float samples;
    vec3 fast;
    uint last_seen;
};

layout(buffer_reference, scalar) coherent buffer RcUintBuffer { uint data[]; };
layout(buffer_reference, scalar) coherent buffer RcAccumBuffer { uvec4 data[]; };
layout(buffer_reference, scalar) buffer RcEntryBuffer { RcEntry data[]; };
layout(buffer_reference, scalar) buffer RcAnchorBuffer { vec4 data[]; };
layout(buffer_reference, scalar) coherent buffer RcCellBuffer {
    uint args[3];
    uint count;
    uint append;
    uint _pad[3];
    uint list[];
};

layout(buffer_reference, scalar) readonly buffer RadianceCache {
    RcUintBuffer checksums;
    RcAccumBuffer accum;
    RcEntryBuffer entries;
    RcAnchorBuffer anchors;
    RcCellBuffer cells;
    vec4 camera;
    uint mask;
    uint frame;
    uint stale_frames;
    uint cell_budget;
    float base_cell;
    float lod_scale;
    float _pad1;
    float _pad2;
};

uint rc_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

vec2 rc_oct_wrap(vec2 p_v) {
    return (1.0 - abs(p_v.yx)) * vec2(p_v.x >= 0.0 ? 1.0 : -1.0, p_v.y >= 0.0 ? 1.0 : -1.0);
}

uint rc_pack_normal(vec3 p_n) {
    vec2 o = p_n.xy / (abs(p_n.x) + abs(p_n.y) + abs(p_n.z));
    if (p_n.z < 0.0) o = rc_oct_wrap(o);
    return packSnorm2x16(o);
}

vec3 rc_unpack_normal(uint p_packed) {
    vec2 o = unpackSnorm2x16(p_packed);
    vec3 n = vec3(o, 1.0 - abs(o.x) - abs(o.y));
    if (n.z < 0.0) n.xy = rc_oct_wrap(n.xy);
    return normalize(n);
}

float rc_level_f(RadianceCache p_c, vec3 p_world) {
    const float d = distance(p_world, p_c.camera.xyz);
    return log2(max(d * p_c.lod_scale / p_c.base_cell, 1.0));
}

uint rc_level(RadianceCache p_c, vec3 p_world) {
    return uint(clamp(ceil(rc_level_f(p_c, p_world)), 0.0, RC_LEVEL_MAX));
}

uint rc_level_dither(RadianceCache p_c, vec3 p_world, float p_rand) {
    return uint(clamp(ceil(rc_level_f(p_c, p_world) + p_rand - 0.5), 0.0, RC_LEVEL_MAX));
}

float rc_cell_size(RadianceCache p_c, uint p_level) {
    return p_c.base_cell * exp2(float(p_level));
}

uint rc_normal_bin(vec3 p_n) {
    const vec3 a = abs(p_n);
    const uint axis = a.x >= a.y && a.x >= a.z ? 0u : (a.y >= a.z ? 1u : 2u);
    return axis * 2u + (p_n[axis] < 0.0 ? 1u : 0u);
}

void rc_key(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, out uint r_hash, out uint r_check) {
    const ivec3 g = ivec3(floor(p_world / rc_cell_size(p_c, p_level)));
    const uint tag = p_level * 8u + rc_normal_bin(p_n);
    r_hash = rc_hash(uint(g.x) ^ rc_hash(uint(g.y) ^ rc_hash(uint(g.z) ^ rc_hash(tag))));
    r_check = rc_hash(uint(g.x) * 0x8da6b343u ^ uint(g.y) * 0xd8163841u ^ uint(g.z) * 0xcb1ab31fu ^ tag * 0x165667b1u) | 1u;
}

uint rc_insert(RadianceCache p_c, uint p_hash, uint p_check) {
    RcUintBuffer checksums = p_c.checksums;
    for (uint i = 0u; i < RC_PROBES; i++) {
        const uint s = (p_hash + i) & p_c.mask;
        const uint prev = atomicCompSwap(checksums.data[s], 0u, p_check);
        if (prev == 0u || prev == p_check) return s;
    }
    return RC_NONE;
}

uint rc_find(RadianceCache p_c, uint p_hash, uint p_check) {
    RcUintBuffer checksums = p_c.checksums;
    for (uint i = 0u; i < RC_PROBES; i++) {
        const uint s = (p_hash + i) & p_c.mask;
        if (checksums.data[s] == p_check) return s;
    }
    return RC_NONE;
}

void rc_touch_level(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    const uint s = rc_insert(p_c, h, check);
    if (s == RC_NONE) return;
    RcEntryBuffer entries = p_c.entries;
    entries.data[s].last_seen = p_c.frame;
    RcAnchorBuffer anchors = p_c.anchors;
    anchors.data[s] = vec4(p_world, uintBitsToFloat(rc_pack_normal(p_n)));
}

void rc_touch(RadianceCache p_c, vec3 p_world, vec3 p_n) {
    rc_touch_level(p_c, p_world, p_n, rc_level(p_c, p_world));
}

void rc_touch_levels(RadianceCache p_c, vec3 p_world, vec3 p_n) {
    const uint level = uint(clamp(ceil(rc_level_f(p_c, p_world) - 0.5) - 1.0, 0.0, RC_LEVEL_MAX));
    for (uint l = level; l < level + RC_TOUCH_LEVELS; l++) rc_touch_level(p_c, p_world, p_n, l);
}

void rc_feed_slot(RadianceCache p_c, uint p_slot, vec3 p_radiance) {
    const uvec3 q = uvec3(max(p_radiance, vec3(0.0)) * RC_ACCUM_SCALE + 0.5);
    RcAccumBuffer accum = p_c.accum;
    atomicAdd(accum.data[p_slot].x, q.x);
    atomicAdd(accum.data[p_slot].y, q.y);
    atomicAdd(accum.data[p_slot].z, q.z);
    atomicAdd(accum.data[p_slot].w, 1u);
}

vec3 rc_jitter(RadianceCache p_c, vec3 p_world, vec3 p_n, vec2 p_rand) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    const float size = rc_cell_size(p_c, rc_level(p_c, p_world));
    return p_world + (t * (p_rand.x - 0.5) + b * (p_rand.y - 0.5)) * size;
}

float rc_fetch(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, bool p_fast, out vec3 r_radiance) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    const uint s = rc_find(p_c, h, check);
    r_radiance = vec3(0.0);
    if (s == RC_NONE) return 0.0;
    RcEntryBuffer entries = p_c.entries;
    const float samples = entries.data[s].samples;
    if (samples <= 0.0) return 0.0;
    r_radiance = p_fast ? entries.data[s].fast : entries.data[s].slow;
    return samples;
}

float rc_fetch_level(RadianceCache p_c, vec3 p_world, vec3 p_n, vec3 p_t, vec3 p_b, uint p_level, bool p_fast, out vec3 r_radiance) {
    const float own = rc_fetch(p_c, p_world, p_n, p_level, p_fast, r_radiance);
    if (own > 0.0) return own;
    const float size = rc_cell_size(p_c, p_level);
    vec3 sum = vec3(0.0);
    float samples = 0.0;
    float count = 0.0;
    vec3 v;
    float n;
    n = rc_fetch(p_c, p_world + p_t * size, p_n, p_level, p_fast, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world - p_t * size, p_n, p_level, p_fast, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world + p_b * size, p_n, p_level, p_fast, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world - p_b * size, p_n, p_level, p_fast, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    if (count <= 0.0) return 0.0;
    r_radiance = sum / count;
    return samples / count;
}

bool rc_lookup_at(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, bool p_fast, out vec3 r_radiance) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    vec3 acc = vec3(0.0);
    float remaining = 1.0;
    for (uint l = p_level; l < p_level + RC_FEED_LEVELS; l++) {
        vec3 v;
        const float samples = rc_fetch_level(p_c, p_world, p_n, t, b, l, p_fast, v);
        if (samples <= 0.0) continue;
        const float w = min(samples / RC_FADE_SAMPLES, 1.0);
        acc += v * (remaining * w);
        remaining *= 1.0 - w;
        if (remaining < RC_FADE_DONE) break;
    }
    const float total = 1.0 - remaining;
    r_radiance = total > 0.0 ? acc / total : vec3(0.0);
    return total > 0.0;
}

bool rc_lookup(RadianceCache p_c, vec3 p_world, vec3 p_n, bool p_fast, out vec3 r_radiance) {
    return rc_lookup_at(p_c, p_world, p_n, rc_level(p_c, p_world), p_fast, r_radiance);
}

bool rc_lookup_dither(RadianceCache p_c, vec3 p_world, vec3 p_n, float p_rand, bool p_fast, out vec3 r_radiance) {
    return rc_lookup_at(p_c, p_world, p_n, rc_level_dither(p_c, p_world, p_rand), p_fast, r_radiance);
}

#endif
