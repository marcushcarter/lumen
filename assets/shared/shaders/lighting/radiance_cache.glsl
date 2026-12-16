#ifndef RADIANCE_CACHE_GLSL
#define RADIANCE_CACHE_GLSL

const uint RC_CAPACITY = 1u << 20u;
const uint RC_MASK = RC_CAPACITY - 1u;
const uint RC_PROBES = 8u;
const float RC_CELL = 0.25;
const float RC_LOD_RATIO = 0.04;
const float RC_LEVEL_MAX = 15.0;
const float RC_SCALE = 4096.0;
const uint RC_FRAME_SAMPLES = 4096u;
const float RC_RADIANCE_MAX = 32.0;
const uint RC_NONE = 0xFFFFFFFFu;
const vec3 RC_LUMA = vec3(0.2126, 0.7152, 0.0722);

layout(buffer_reference, scalar) buffer RadianceCacheBuffer {
    uint keys[RC_CAPACITY];
    uint accum[RC_CAPACITY * 4u];
    uvec4 cells[];
};

bool rc_on(RadianceCacheBuffer p_c) {
    return any(notEqual(uvec2(p_c), uvec2(0u)));
}

uint rc_hash(uint p_x) {
    uint s = p_x * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}

uint rc_level(vec3 p_p, vec3 p_camera) {
    return uint(clamp(floor(log2(max(distance(p_p, p_camera) * RC_LOD_RATIO / RC_CELL, 1.0))), 0.0, RC_LEVEL_MAX));
}

float rc_size(uint p_level) {
    return RC_CELL * exp2(float(p_level));
}

void rc_cell(vec3 p_p, vec3 p_n, uint p_level, out uint r_slot, out uint r_key) {
    const ivec3 c = ivec3(floor(p_p / rc_size(p_level)));
    const uint octant = (p_n.x >= 0.0 ? 1u : 0u) | (p_n.y >= 0.0 ? 2u : 0u) | (p_n.z >= 0.0 ? 4u : 0u);
    const uint tag = p_level | (octant << 4u);
    r_slot = rc_hash(uint(c.x) + rc_hash(uint(c.y) + rc_hash(uint(c.z) + rc_hash(tag)))) & RC_MASK;
    r_key = max(rc_hash((uint(c.x) * 73856093u) ^ (uint(c.y) * 19349663u) ^ (uint(c.z) * 83492791u) ^ (tag * 2654435761u)), 1u);
}

uint rc_find(RadianceCacheBuffer p_c, uint p_slot, uint p_key) {
    for (uint i = 0u; i < RC_PROBES; i++) {
        const uint index = (p_slot + i) & RC_MASK;
        const uint key = p_c.keys[index];
        if (key == p_key) return index;
        if (key == 0u) return RC_NONE;
    }
    return RC_NONE;
}

uint rc_insert(RadianceCacheBuffer p_c, uint p_slot, uint p_key) {
    for (uint i = 0u; i < RC_PROBES; i++) {
        const uint index = (p_slot + i) & RC_MASK;
        const uint prev = atomicCompSwap(p_c.keys[index], 0u, p_key);
        if (prev == 0u || prev == p_key) return index;
    }
    return RC_NONE;
}

vec3 rc_jitter(vec3 p_p, vec3 p_n, float p_size, vec2 p_u) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return p_p + (t * (p_u.x - 0.5) + b * (p_u.y - 0.5)) * p_size;
}

bool rc_read(RadianceCacheBuffer p_c, vec3 p_camera, vec3 p_p, vec3 p_n, vec2 p_u, out vec3 r_radiance) {
    r_radiance = vec3(0.0);
    if (!rc_on(p_c)) return false;
    const uint level = rc_level(p_p, p_camera);
    uint slot;
    uint key;
    rc_cell(rc_jitter(p_p, p_n, rc_size(level), p_u), p_n, level, slot, key);
    const uint index = rc_find(p_c, slot, key);
    if (index == RC_NONE) return false;
    const uvec4 cell = p_c.cells[index];
    if ((cell.w & 0xFFFFu) == 0u) return false;
    r_radiance = vec3(unpackHalf2x16(cell.x), unpackHalf2x16(cell.y).x);
    return true;
}

void rc_add(RadianceCacheBuffer p_c, vec3 p_camera, vec3 p_p, vec3 p_n, vec3 p_radiance) {
    if (!rc_on(p_c) || any(isnan(p_radiance)) || any(isinf(p_radiance))) return;
    vec3 r = max(p_radiance, vec3(0.0));
    const float l = dot(r, RC_LUMA);
    if (l > RC_RADIANCE_MAX) r *= RC_RADIANCE_MAX / l;
    uint slot;
    uint key;
    rc_cell(p_p, p_n, rc_level(p_p, p_camera), slot, key);
    const uint index = rc_insert(p_c, slot, key);
    if (index == RC_NONE) return;
    const uint base = index * 4u;
    if (atomicAdd(p_c.accum[base + 3u], 1u) >= RC_FRAME_SAMPLES) return;
    const uvec3 q = uvec3(r * RC_SCALE + 0.5);
    if (q.x != 0u) atomicAdd(p_c.accum[base], q.x);
    if (q.y != 0u) atomicAdd(p_c.accum[base + 1u], q.y);
    if (q.z != 0u) atomicAdd(p_c.accum[base + 2u], q.z);
}

#endif
