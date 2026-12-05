#ifndef RADIANCE_CACHE_GLSL
#define RADIANCE_CACHE_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint RC_NONE = 0xFFFFFFFFu;
const uint RC_PROBES = 8u;
const float RC_LEVEL_MAX = 10.0;
const float RC_ACCUM_SCALE = 256.0;
const float RC_SLOW_SAMPLES = 256.0;
const float RC_FAST_SAMPLES = 24.0;
const uint RC_FEED_LEVELS = 4u;

struct RcEntry {
    vec3 slow;
    float samples;
    vec3 fast;
    uint last_seen;
};

layout(buffer_reference, scalar) coherent buffer RcUintBuffer { uint data[]; };
layout(buffer_reference, scalar) coherent buffer RcAccumBuffer { uvec4 data[]; };
layout(buffer_reference, scalar) buffer RcEntryBuffer { RcEntry data[]; };

layout(buffer_reference, scalar) readonly buffer RadianceCache {
    RcUintBuffer checksums;
    RcAccumBuffer accum;
    RcEntryBuffer entries;
    vec4 camera;
    uint mask;
    uint frame;
    uint stale_frames;
    uint _pad0;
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

uint rc_level(RadianceCache p_c, vec3 p_world) {
    const float d = distance(p_world, p_c.camera.xyz);
    return uint(clamp(ceil(log2(max(d * p_c.lod_scale / p_c.base_cell, 1.0))), 0.0, RC_LEVEL_MAX));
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

void rc_feed_level(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, uvec3 p_q) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    const uint s = rc_insert(p_c, h, check);
    if (s == RC_NONE) return;
    RcAccumBuffer accum = p_c.accum;
    atomicAdd(accum.data[s].x, p_q.x);
    atomicAdd(accum.data[s].y, p_q.y);
    atomicAdd(accum.data[s].z, p_q.z);
    atomicAdd(accum.data[s].w, 1u);
    RcEntryBuffer entries = p_c.entries;
    entries.data[s].last_seen = p_c.frame;
}

void rc_feed(RadianceCache p_c, vec3 p_world, vec3 p_n, vec3 p_radiance) {
    const uvec3 q = uvec3(max(p_radiance, vec3(0.0)) * RC_ACCUM_SCALE + 0.5);
    const uint level = rc_level(p_c, p_world);
    for (uint l = level; l < level + RC_FEED_LEVELS; l++) rc_feed_level(p_c, p_world, p_n, l, q);
}

vec3 rc_jitter(RadianceCache p_c, vec3 p_world, vec3 p_n, vec2 p_rand) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    const float size = rc_cell_size(p_c, rc_level(p_c, p_world));
    return p_world + (t * (p_rand.x - 0.5) + b * (p_rand.y - 0.5)) * size;
}

bool rc_fetch(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, bool p_fast, out vec3 r_radiance) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    const uint s = rc_find(p_c, h, check);
    RcEntryBuffer entries = p_c.entries;
    if (s == RC_NONE || entries.data[s].samples <= 0.0) return false;
    r_radiance = p_fast ? entries.data[s].fast : entries.data[s].slow;
    return true;
}

bool rc_lookup(RadianceCache p_c, vec3 p_world, vec3 p_n, bool p_fast, out vec3 r_radiance) {
    r_radiance = vec3(0.0);
    const uint level = rc_level(p_c, p_world);
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    for (uint l = level; l < level + RC_FEED_LEVELS; l++) {
        if (rc_fetch(p_c, p_world, p_n, l, p_fast, r_radiance)) return true;
        const float size = rc_cell_size(p_c, l);
        vec3 sum = vec3(0.0);
        float count = 0.0;
        vec3 v;
        if (rc_fetch(p_c, p_world + t * size, p_n, l, p_fast, v)) { sum += v; count += 1.0; }
        if (rc_fetch(p_c, p_world - t * size, p_n, l, p_fast, v)) { sum += v; count += 1.0; }
        if (rc_fetch(p_c, p_world + b * size, p_n, l, p_fast, v)) { sum += v; count += 1.0; }
        if (rc_fetch(p_c, p_world - b * size, p_n, l, p_fast, v)) { sum += v; count += 1.0; }
        if (count > 0.0) {
            r_radiance = sum / count;
            return true;
        }
    }
    return false;
}

#endif
