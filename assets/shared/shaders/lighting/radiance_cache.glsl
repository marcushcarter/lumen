#ifndef RADIANCE_CACHE_GLSL
#define RADIANCE_CACHE_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint RC_NONE = 0xFFFFFFFFu;
const uint RC_EMPTY = 0u;
const uint RC_TOMB = 2u;
const float RC_MIN_SAMPLES = 4.0;
const uint RC_PROBES = 8u;
const float RC_LEVEL_MAX = 10.0;
const float RC_ACCUM_SCALE = 256.0;
const float RC_SLOW_SAMPLES = 8.0;
const float RC_FAST_SAMPLES = 2.0;
const float RC_FOLLOW_BAND = 0.15;
const float RC_REACT_SAMPLES = 8.0;
const uint RC_COPY_BIT = 0x80000000u;
const float RC_WAKE_SAMPLES = 4.0;
const uint RC_WAKE_FLAG = 0x80000000u;
const float RC_CHANGE_REL = 0.5;
const float RC_CHANGE_ABS = 0.005;
const float RC_DARK_REL = 0.35;
const float RC_DARK_SIGMA = 0.5;
const float RC_CHANGE_DROP = 0.5;
const float RC_CHANGE_SIGMA = 3.0;
const float RC_TREND_BOTH = 2.0;
const uint RC_STABLE_PERIOD = 2u;
const uint RC_CUBE_LEVELS = 2u;
const float RC_SMOOTH_MIN_WEIGHT = 0.05;
const float RC_TENT_RADIUS = 1.5;
const float RC_FIREFLY_SCALE = 4.0;
const float RC_FIREFLY_SCALE_ACTIVE = 8.0;
const float RC_FIREFLY_FLOOR = 0.25;
const vec2 RC_R2 = vec2(0.7548776662, 0.5698402910);
const float RC_SEED_SAMPLES = 4.0;
const uint RC_KEEP_LEVEL = 3u;
const float RC_KEEP_DISTANCE = 100.0;
const float RC_CUBE_FLOOR = 0.1;
const uint RC_STABLE_COARSE_PERIOD = 4u;
const uint RC_COARSE_LEVEL = 2u;
const uint RC_FEED_LEVELS = 4u;
const uint RC_TOUCH_LEVELS = 5u;
const uint RC_CELL_GROUP = 64u;

float rc_luma(vec3 p_c) {
    return dot(p_c, vec3(0.2126, 0.7152, 0.0722));
}

struct RcEntry {
    vec3 slow;
    float samples;
    vec3 fast;
    uint last_seen;
    vec3 recent;
    float moment;
    float slow_low;
    float fast_low;
    float trend;
    float moment_low;
};

layout(buffer_reference, scalar) coherent buffer RcUintBuffer { uint data[]; };
layout(buffer_reference, scalar) coherent buffer RcAccumBuffer { uvec4 data[]; };
layout(buffer_reference, scalar) buffer RcEntryBuffer { RcEntry data[]; };
layout(buffer_reference, scalar) buffer RcAnchorBuffer { vec4 data[]; };
layout(buffer_reference, scalar) coherent buffer RcCellBuffer {
    uint args[3];
    uint count;
    uint append;
    uint stable_count;
    uint stable_append;
    uint threads;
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
    float wake_radius;
    uint wake_count;
    vec4 wake_min[16];
    vec4 wake_max[16];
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

uint rc_pack_anchor(vec3 p_n, uint p_level) {
    vec2 o = p_n.xy / (abs(p_n.x) + abs(p_n.y) + abs(p_n.z));
    if (p_n.z < 0.0) o = rc_oct_wrap(o);
    const uvec2 q = uvec2(clamp(o * 0.5 + 0.5, 0.0, 1.0) * 4095.0 + 0.5);
    return q.x | (q.y << 12u) | (p_level << 24u);
}

vec3 rc_anchor_normal(uint p_packed) {
    const vec2 o = vec2(uvec2(p_packed & 0xFFFu, (p_packed >> 12u) & 0xFFFu)) / 4095.0 * 2.0 - 1.0;
    vec3 n = vec3(o, 1.0 - abs(o.x) - abs(o.y));
    if (n.z < 0.0) n.xy = rc_oct_wrap(n.xy);
    return normalize(n);
}

uint rc_anchor_level(uint p_packed) {
    return p_packed >> 24u;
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

bool rc_live(uint p_check) {
    return (p_check & 1u) != 0u;
}

uint rc_insert(RadianceCache p_c, uint p_hash, uint p_check, out bool r_new) {
    r_new = false;
    RcUintBuffer checksums = p_c.checksums;
    for (uint attempt = 0u; attempt < 2u; attempt++) {
        uint free_slot = RC_NONE;
        uint free_value = RC_EMPTY;
        for (uint i = 0u; i < RC_PROBES; i++) {
            const uint s = (p_hash + i) & p_c.mask;
            const uint c = checksums.data[s];
            if (c == p_check) return s;
            if (!rc_live(c) && free_slot == RC_NONE) {
                free_slot = s;
                free_value = c;
            }
            if (c == RC_EMPTY) break;
        }
        if (free_slot == RC_NONE) return RC_NONE;
        const uint prev = atomicCompSwap(checksums.data[free_slot], free_value, p_check);
        r_new = prev == free_value;
        if (prev == free_value || prev == p_check) return free_slot;
    }
    return RC_NONE;
}

uint rc_find(RadianceCache p_c, uint p_hash, uint p_check) {
    RcUintBuffer checksums = p_c.checksums;
    for (uint i = 0u; i < RC_PROBES; i++) {
        const uint s = (p_hash + i) & p_c.mask;
        const uint c = checksums.data[s];
        if (c == p_check) return s;
        if (c == RC_EMPTY) return RC_NONE;
    }
    return RC_NONE;
}

void rc_feed_slot(RadianceCache p_c, uint p_slot, vec3 p_radiance) {
    const uvec3 q = uvec3(max(p_radiance, vec3(0.0)) * RC_ACCUM_SCALE + 0.5);
    RcAccumBuffer accum = p_c.accum;
    atomicAdd(accum.data[p_slot].x, q.x);
    atomicAdd(accum.data[p_slot].y, q.y);
    atomicAdd(accum.data[p_slot].z, q.z);
    atomicAdd(accum.data[p_slot].w, 1u);
}

vec3 rc_jitter_level(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, vec2 p_rand) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    const float size = rc_cell_size(p_c, p_level);
    return p_world + (t * (p_rand.x - 0.5) + b * (p_rand.y - 0.5)) * size;
}

bool rc_changing(RadianceCache p_c, vec3 p_world, vec3 p_n) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, rc_level(p_c, p_world), h, check);
    const uint s = rc_find(p_c, h, check);
    if (s == RC_NONE) return true;
    RcEntryBuffer entries = p_c.entries;
    const RcEntry e = entries.data[s];
    return e.samples < RC_REACT_SAMPLES || e.trend != 0.0;
}

const uint RC_VALUE_SLOW = 0u;
const uint RC_VALUE_FAST = 1u;
const uint RC_VALUE_RECENT = 2u;

float rc_fetch(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, uint p_value, out vec3 r_radiance) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    const uint s = rc_find(p_c, h, check);
    r_radiance = vec3(0.0);
    if (s == RC_NONE) return 0.0;
    RcEntryBuffer entries = p_c.entries;
    const float samples = abs(entries.data[s].samples);
    if (samples < RC_MIN_SAMPLES) return 0.0;
    r_radiance = p_value == RC_VALUE_RECENT ? entries.data[s].recent : (p_value == RC_VALUE_FAST ? entries.data[s].fast : entries.data[s].slow);
    return samples;
}

float rc_fetch_level(RadianceCache p_c, vec3 p_world, vec3 p_n, vec3 p_t, vec3 p_b, uint p_level, uint p_value, out vec3 r_radiance) {
    const float own = rc_fetch(p_c, p_world, p_n, p_level, p_value, r_radiance);
    if (own > 0.0) return own;
    const float size = rc_cell_size(p_c, p_level);
    vec3 sum = vec3(0.0);
    float samples = 0.0;
    float count = 0.0;
    vec3 v;
    float n;
    n = rc_fetch(p_c, p_world + p_t * size, p_n, p_level, p_value, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world - p_t * size, p_n, p_level, p_value, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world + p_b * size, p_n, p_level, p_value, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    n = rc_fetch(p_c, p_world - p_b * size, p_n, p_level, p_value, v); if (n > 0.0) { sum += v; samples += n; count += 1.0; }
    if (count <= 0.0) return 0.0;
    r_radiance = sum / count;
    return samples / count;
}

bool rc_lookup_at(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, uint p_value, out vec3 r_radiance) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    if (rc_fetch_level(p_c, p_world, p_n, t, b, p_level, p_value, r_radiance) > 0.0) return true;
    for (uint l = p_level + 1u; l < p_level + RC_FEED_LEVELS; l++) {
        if (rc_fetch(p_c, p_world, p_n, l, p_value, r_radiance) > 0.0) return true;
    }
    for (uint l = p_level + 1u; l <= p_level + RC_CUBE_LEVELS; l++) {
        vec3 sum = vec3(0.0);
        float wsum = 0.0;
        for (uint axis = 0u; axis < 6u; axis++) {
            vec3 e = vec3(0.0);
            e[axis >> 1u] = (axis & 1u) != 0u ? -1.0 : 1.0;
            vec3 v;
            if (rc_fetch(p_c, p_world, e, l, p_value, v) <= 0.0) continue;
            const float w = max(dot(p_n, e), 0.0) + RC_CUBE_FLOOR;
            sum += v * w;
            wsum += w;
        }
        if (wsum > 0.0) {
            r_radiance = sum / wsum;
            return true;
        }
    }
    r_radiance = vec3(0.0);
    return false;
}

bool rc_lookup_smooth(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level, uint p_value, out vec3 r_radiance) {
    const vec3 a = abs(p_n);
    const uint major = a.x >= a.y && a.x >= a.z ? 0u : (a.y >= a.z ? 1u : 2u);
    const uint u = (major + 1u) % 3u;
    const uint v = (major + 2u) % 3u;
    const float size = rc_cell_size(p_c, p_level);
    const vec2 g = vec2(p_world[u], p_world[v]) / size;
    const vec2 base = floor(g);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            const vec2 cell = base + vec2(float(x), float(y));
            const vec2 d = abs(g - (cell + 0.5));
            const vec2 w2 = max(1.0 - d / RC_TENT_RADIUS, 0.0);
            const float w = w2.x * w2.y;
            if (w <= 0.0) continue;
            vec3 pos = p_world;
            pos[u] = (cell.x + 0.5) * size;
            pos[v] = (cell.y + 0.5) * size;
            vec3 value;
            if (rc_fetch(p_c, pos, p_n, p_level, p_value, value) <= 0.0) continue;
            sum += value * w;
            wsum += w;
        }
    }
    if (wsum > RC_SMOOTH_MIN_WEIGHT) {
        r_radiance = sum / wsum;
        return true;
    }
    return rc_lookup_at(p_c, p_world, p_n, p_level, p_value, r_radiance);
}

bool rc_lookup(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_value, out vec3 r_radiance) {
    return rc_lookup_at(p_c, p_world, p_n, rc_level(p_c, p_world), p_value, r_radiance);
}

bool rc_lookup_dither(RadianceCache p_c, vec3 p_world, vec3 p_n, float p_rand, uint p_value, out vec3 r_radiance) {
    return rc_lookup_smooth(p_c, p_world, p_n, rc_level_dither(p_c, p_world, p_rand), p_value, r_radiance);
}

void rc_touch_level(RadianceCache p_c, vec3 p_world, vec3 p_n, uint p_level) {
    uint h;
    uint check;
    rc_key(p_c, p_world, p_n, p_level, h, check);
    bool created;
    const uint s = rc_insert(p_c, h, check, created);
    if (s == RC_NONE) return;
    RcEntryBuffer entries = p_c.entries;
    if (created) {
        vec3 seed;
        if (rc_lookup_at(p_c, p_world, p_n, min(p_level + 1u, uint(RC_LEVEL_MAX)), RC_VALUE_SLOW, seed)) entries.data[s] = RcEntry(seed, RC_SEED_SAMPLES, seed, p_c.frame, seed, rc_luma(seed) * rc_luma(seed), rc_luma(seed), rc_luma(seed), 0.0, rc_luma(seed) * rc_luma(seed));
        else entries.data[s].last_seen = p_c.frame;
    } else {
        entries.data[s].last_seen = p_c.frame;
    }
    RcAnchorBuffer anchors = p_c.anchors;
    anchors.data[s] = vec4(p_world, uintBitsToFloat(rc_pack_anchor(p_n, p_level)));
}

void rc_touch(RadianceCache p_c, vec3 p_world, vec3 p_n) {
    rc_touch_level(p_c, p_world, p_n, rc_level(p_c, p_world));
}

void rc_touch_levels(RadianceCache p_c, vec3 p_world, vec3 p_n) {
    const uint level = uint(clamp(ceil(rc_level_f(p_c, p_world) - 0.5) - 1.0, 0.0, RC_LEVEL_MAX));
    for (uint l = level; l < level + RC_TOUCH_LEVELS; l++) rc_touch_level(p_c, p_world, p_n, l);
}

#endif
