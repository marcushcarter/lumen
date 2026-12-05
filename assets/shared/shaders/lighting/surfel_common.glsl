#ifndef SURFEL_COMMON_GLSL
#define SURFEL_COMMON_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint SURFEL_CASCADES = 7u;
const uint SURFEL_GRID = 16u;
const uint SURFEL_GRID_CELLS = SURFEL_GRID * SURFEL_GRID * SURFEL_GRID;
const uint SURFEL_CELLS = SURFEL_CASCADES * SURFEL_GRID_CELLS;
const uint SURFEL_SCAN_BLOCK = 1024u;
const uint SURFEL_SCAN_BLOCKS = SURFEL_CELLS / SURFEL_SCAN_BLOCK;
const uint SURFEL_NONE = 0xFFFFFFFFu;
const float SURFEL_HISTORY_MAX = 128.0;
const float SURFEL_SETTLE_SAMPLES = 48u;
const float SURFEL_ERROR_TARGET = 0.05;
const float SURFEL_YOUNG_RAYS = 3.0;
const vec3 SURFEL_LUMA = vec3(0.2126, 0.7152, 0.0722);
const uint SURFEL_ALIVE = 1u << 31u;
const uint SURFEL_PLACED = 1u << 30u;
const uint SURFEL_KIND_SHIFT = 28u;
const uint SURFEL_KIND_RIGID = 0u;
const uint SURFEL_KIND_SKINNED = 1u;
const uint SURFEL_KIND_TERRAIN = 2u;
const uint SURFEL_JOINT_MASK = 0xFFFFu;
const float SURFEL_BLEND = 2.5;
const float SURFEL_CORE_NORMAL = 0.7;
const float SURFEL_PLANE = 0.5;
const float SURFEL_PLANE_SOFT = 0.25;
const float SURFEL_FULL_WEIGHT = 0.3;
const float SURFEL_FADE_FLOOR = 1e-3;
const float SURFEL_SIZE_RELEASE_SMALL = 0.5;
const float SURFEL_SIZE_FADE_SMALL = 0.7;
const float SURFEL_SIZE_FADE_BIG = 1.4;
const float SURFEL_SIZE_RELEASE_BIG = 2.0;
const float SURFEL_MIN_WEIGHT = 1e-4;
const float SURFEL_ACCUM_SCALE = 256.0;

struct Surfel {
    vec3 local;
    uint normal;
    uint entity;
    uint mesh;
    uint flags;
    float radius;
};

struct SurfelWorld {
    vec3 position;
    float radius;
    uint normal;
    float fade;
};

struct SurfelLight {
    vec3 slow;
    float history;
    vec3 fast;
    float variance;
};

struct SurfelMeta {
    uint last_seen;
    uint samples;
};

struct SurfelEntry {
    uint entity;
    uint mesh;
    uint instance;
    uint _pad;
};

layout(buffer_reference, scalar) coherent buffer SurfelCounterBuffer {
    uint free_top;
    uint alive;
    uint spawned;
    uint in_count;
    uint appended;
    uint rays;
    uint rays_next;
    uint requested;
    float ray_scale;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};
layout(buffer_reference, scalar) buffer SurfelUintBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer SurfelDataBuffer { Surfel data[]; };
layout(buffer_reference, scalar) buffer SurfelWorldBuffer { SurfelWorld data[]; };
layout(buffer_reference, scalar) buffer SurfelLightBuffer { SurfelLight data[]; };
layout(buffer_reference, scalar) buffer SurfelMetaBuffer { SurfelMeta data[]; };
layout(buffer_reference, scalar) buffer SurfelAccumBuffer { uvec4 data[]; };
layout(buffer_reference, scalar) buffer SurfelVisBuffer { vec2 data[]; };
layout(buffer_reference, scalar) readonly buffer SurfelEntryBuffer { SurfelEntry data[]; };

layout(buffer_reference, scalar) readonly buffer SurfelHeader {
    SurfelCounterBuffer counters;
    SurfelUintBuffer free_list;
    SurfelDataBuffer surfels;
    SurfelWorldBuffer world;
    SurfelLightBuffer light;
    SurfelMetaBuffer meta;
    SurfelAccumBuffer accum;
    SurfelUintBuffer alive;
    SurfelUintBuffer alive_prev;
    SurfelUintBuffer ray_list;
    SurfelUintBuffer ray_list_next;
    SurfelUintBuffer cell_count;
    SurfelUintBuffer cell_offset;
    SurfelUintBuffer block_offset;
    SurfelUintBuffer cell_items;
    SurfelUintBuffer ray_sorted;
    SurfelUintBuffer ray_bins;
    SurfelVisBuffer vis;
    SurfelEntryBuffer entries;
    vec4 cascade[SURFEL_CASCADES];
    uint entry_mask;
    uint frame;
    uint capacity;
    uint item_capacity;
    uint ray_budget;
    uint static_instances;
    float radius_scale;
    float radius_min;
    float radius_max;
    uint stale_frames;
};

vec2 surfel_oct_encode(vec3 p_n) {
    vec2 p = p_n.xy * (1.0 / (abs(p_n.x) + abs(p_n.y) + abs(p_n.z)));
    if (p_n.z < 0.0) p = (1.0 - abs(p.yx)) * vec2(p.x >= 0.0 ? 1.0 : -1.0, p.y >= 0.0 ? 1.0 : -1.0);
    return p;
}

uint surfel_pack_normal(vec3 p_n) {
    return packSnorm2x16(surfel_oct_encode(p_n));
}

vec3 surfel_unpack_normal(uint p_packed) {
    const vec2 f = unpackSnorm2x16(p_packed);
    vec3 n = vec3(f, 1.0 - abs(f.x) - abs(f.y));
    const float t = clamp(-n.z, 0.0, 1.0);
    n.xy += vec2(n.x >= 0.0 ? -t : t, n.y >= 0.0 ? -t : t);
    return normalize(n);
}

uint surfel_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

float surfel_error(SurfelLight p_l) {
    return sqrt(max(p_l.variance, 0.0) / max(p_l.history, 1.0)) / max(dot(p_l.slow, SURFEL_LUMA), 1e-3);
}

void surfel_request_rays(SurfelHeader p_h, uint p_slot, uint p_count) {
    if (p_count == 0u) return;
    SurfelCounterBuffer counters = p_h.counters;
    SurfelUintBuffer list = p_h.ray_list_next;
    const uint base = atomicAdd(counters.rays_next, p_count);
    for (uint k = 0u; k < p_count && base + k < p_h.ray_budget; k++) list.data[base + k] = p_slot;
}

uint surfel_kind(uint p_flags) {
    return (p_flags >> SURFEL_KIND_SHIFT) & 3u;
}

uint surfel_entry_hash(uint p_entity, uint p_mesh) {
    return (p_entity * 0x9E3779B1u) ^ (p_mesh * 0x85EBCA77u);
}

uint surfel_find_instance(SurfelHeader p_h, uint p_entity, uint p_mesh) {
    SurfelEntryBuffer entries = p_h.entries;
    uint i = surfel_entry_hash(p_entity, p_mesh) & p_h.entry_mask;
    for (uint probe = 0u; probe <= p_h.entry_mask; probe++) {
        const SurfelEntry e = entries.data[i];
        if (e.entity == SURFEL_NONE) return SURFEL_NONE;
        if (e.entity == p_entity && e.mesh == p_mesh) return e.instance;
        i = (i + 1u) & p_h.entry_mask;
    }
    return SURFEL_NONE;
}

bool surfel_grid_coord(SurfelHeader p_h, uint p_cascade, vec3 p_world, out ivec3 r_g) {
    r_g = ivec3(floor((p_world - p_h.cascade[p_cascade].xyz) / p_h.cascade[p_cascade].w));
    return all(greaterThanEqual(r_g, ivec3(0))) && all(lessThan(r_g, ivec3(SURFEL_GRID)));
}

uint surfel_cell_index(uint p_cascade, ivec3 p_g) {
    return p_cascade * SURFEL_GRID_CELLS + (uint(p_g.z) * SURFEL_GRID + uint(p_g.y)) * SURFEL_GRID + uint(p_g.x);
}

const uint SURFEL_RAY_BINS = 4096u;
const uint SURFEL_RAY_BIN_DEAD = SURFEL_CASCADES * 512u;

uint surfel_ray_bin(SurfelHeader p_h, uint p_slot) {
    SurfelDataBuffer data = p_h.surfels;
    if ((data.data[p_slot].flags & SURFEL_ALIVE) == 0u) return SURFEL_RAY_BIN_DEAD;
    SurfelWorldBuffer world = p_h.world;
    const vec3 pos = world.data[p_slot].position;
    for (uint c = 0u; c < SURFEL_CASCADES; c++) {
        ivec3 g;
        if (surfel_grid_coord(p_h, c, pos, g)) {
            const uvec3 b = uvec3(g) >> 1u;
            return c * 512u + (b.z * 8u + b.y) * 8u + b.x;
        }
    }
    return SURFEL_RAY_BIN_DEAD;
}

bool surfel_cell_at(SurfelHeader p_h, vec3 p_world, out uint r_cascade, out uint r_cell) {
    r_cascade = 0u;
    r_cell = 0u;
    for (uint c = 0u; c < SURFEL_CASCADES; c++) {
        ivec3 g;
        if (surfel_grid_coord(p_h, c, p_world, g)) {
            r_cascade = c;
            r_cell = surfel_cell_index(c, g);
            return true;
        }
    }
    return false;
}

uint surfel_cell_begin(SurfelHeader p_h, uint p_cell) {
    SurfelUintBuffer cell_offset = p_h.cell_offset;
    SurfelUintBuffer block_offset = p_h.block_offset;
    return cell_offset.data[p_cell] + block_offset.data[p_cell / SURFEL_SCAN_BLOCK];
}

void surfel_cell_range(SurfelHeader p_h, uint p_cell, out uint r_begin, out uint r_end) {
    r_begin = min(surfel_cell_begin(p_h, p_cell), p_h.item_capacity);
    r_end = min(surfel_cell_begin(p_h, p_cell + 1u), p_h.item_capacity);
}

bool surfel_box_inside(SurfelHeader p_h, vec3 p_lo, vec3 p_hi, uint p_cascade) {
    const vec4 c = p_h.cascade[p_cascade];
    return all(greaterThanEqual(p_lo, c.xyz)) && all(lessThanEqual(p_hi, c.xyz + c.w * float(SURFEL_GRID)));
}

void surfel_visit_cells(SurfelHeader p_h, uint p_slot, vec3 p_pos, float p_radius, bool p_insert) {
    SurfelUintBuffer counts = p_h.cell_count;
    SurfelUintBuffer items = p_h.cell_items;
    const vec3 box_lo = p_pos - p_radius;
    const vec3 box_hi = p_pos + p_radius;
    for (uint cascade = 0u; cascade < SURFEL_CASCADES; cascade++) {
        const vec4 c = p_h.cascade[cascade];
        const ivec3 lo = max(ivec3(floor((box_lo - c.xyz) / c.w)), ivec3(0));
        const ivec3 hi = min(ivec3(floor((box_hi - c.xyz) / c.w)), ivec3(int(SURFEL_GRID) - 1));
        if (any(greaterThan(lo, hi))) continue;
        const bool finer = cascade > 0u;
        if (finer && surfel_box_inside(p_h, box_lo, box_hi, cascade - 1u)) continue;
        for (int z = lo.z; z <= hi.z; z++) {
            for (int y = lo.y; y <= hi.y; y++) {
                for (int x = lo.x; x <= hi.x; x++) {
                    const vec3 cell_lo = c.xyz + vec3(x, y, z) * c.w;
                    if (finer && surfel_box_inside(p_h, cell_lo, cell_lo + c.w, cascade - 1u)) continue;
                    const uint cell = surfel_cell_index(cascade, ivec3(x, y, z));
                    if (p_insert) {
                        const uint at = surfel_cell_begin(p_h, cell) + atomicAdd(counts.data[cell], 0xFFFFFFFFu) - 1u;
                        if (at < p_h.item_capacity) items.data[at] = p_slot;
                    } else {
                        atomicAdd(counts.data[cell], 1u);
                    }
                }
            }
        }
        if (surfel_box_inside(p_h, box_lo, box_hi, cascade)) break;
    }
}

float surfel_weight(SurfelWorld p_s, vec3 p_world, vec3 p_n) {
    const float r = p_s.radius * SURFEL_BLEND;
    const vec3 d = p_world - p_s.position;
    const float dist2 = dot(d, d);
    const float plane = abs(dot(p_n, d));
    if (dist2 >= r * r || plane >= r * SURFEL_PLANE) return 0.0;
    float nd = max(dot(p_n, surfel_unpack_normal(p_s.normal)), 0.0);
    nd *= nd;
    const float x = 1.0 - dist2 / (r * r);
    const float soft = 1.0 - smoothstep(r * SURFEL_PLANE_SOFT, r * SURFEL_PLANE, plane);
    return x * x * nd * soft;
}

float surfel_core_distance(SurfelWorld p_s, vec3 p_world, vec3 p_n) {
    const vec3 d = p_world - p_s.position;
    if (dot(p_n, surfel_unpack_normal(p_s.normal)) < SURFEL_CORE_NORMAL || abs(dot(p_n, d)) > p_s.radius * SURFEL_PLANE) return 3.4e38;
    return length(d) / p_s.radius;
}

const uint SURFEL_VIS_BINS = 8u;
const float SURFEL_VIS_UNKNOWN = -1.0;
const float SURFEL_VIS_CORE = 0.5;
const float SURFEL_VIS_MIN_SIGMA = 0.1;
const float SURFEL_VIS_BLEED = 0.3;
const float SURFEL_TWO_PI = 6.28318530718;

void surfel_tangent_frame(vec3 p_n, out vec3 r_t, out vec3 r_b) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    r_t = normalize(cross(up, p_n));
    r_b = cross(p_n, r_t);
}

void surfel_vis_reset(SurfelHeader p_h, uint p_slot) {
    SurfelVisBuffer vis = p_h.vis;
    for (uint k = 0u; k < SURFEL_VIS_BINS; k++) vis.data[p_slot * SURFEL_VIS_BINS + k] = vec2(SURFEL_VIS_UNKNOWN, 0.0);
}

float surfel_vis_bin(vec2 p_m, float p_r, float p_sigma) {
    if (p_m.x < 0.0 || p_r <= p_m.x) return 1.0;
    const float var = max(p_m.y - p_m.x * p_m.x, p_sigma * p_sigma);
    const float dr = p_r - p_m.x;
    return clamp((var / (var + dr * dr) - SURFEL_VIS_BLEED) / (1.0 - SURFEL_VIS_BLEED), 0.0, 1.0);
}

float surfel_visibility(SurfelHeader p_h, uint p_slot, SurfelWorld p_s, vec3 p_world) {
    const vec3 n = surfel_unpack_normal(p_s.normal);
    const vec3 d = p_world - p_s.position;
    const vec3 dp = d - n * dot(n, d);
    const float r = length(dp);
    if (r <= p_s.radius * SURFEL_VIS_CORE) return 1.0;
    vec3 t;
    vec3 b;
    surfel_tangent_frame(n, t, b);
    const float a = atan(dot(dp, b), dot(dp, t));
    const float x = fract(a / SURFEL_TWO_PI + 1.0) * float(SURFEL_VIS_BINS) - 0.5;
    const float fx = floor(x);
    const uint i0 = uint(int(fx) + int(SURFEL_VIS_BINS)) % SURFEL_VIS_BINS;
    const uint i1 = (i0 + 1u) % SURFEL_VIS_BINS;
    SurfelVisBuffer vis = p_h.vis;
    const float sigma = p_s.radius * SURFEL_VIS_MIN_SIGMA;
    const float v0 = surfel_vis_bin(vis.data[p_slot * SURFEL_VIS_BINS + i0], r, sigma);
    const float v1 = surfel_vis_bin(vis.data[p_slot * SURFEL_VIS_BINS + i1], r, sigma);
    return mix(v0, v1, x - fx);
}

float surfel_weight_visible(SurfelHeader p_h, uint p_slot, SurfelWorld p_s, vec3 p_world, vec3 p_n) {
    const float w = surfel_weight(p_s, p_world, p_n);
    return w > 0.0 ? w * surfel_visibility(p_h, p_slot, p_s, p_world) : 0.0;
}

bool g_surfel_bounce = false;

vec3 surfel_irradiance(SurfelHeader p_h, vec3 p_world, vec3 p_n, out float r_weight) {
    r_weight = 0.0;
    uint cascade;
    uint cell;
    if (!surfel_cell_at(p_h, p_world, cascade, cell)) return vec3(0.0);
    SurfelUintBuffer items = p_h.cell_items;
    SurfelWorldBuffer world = p_h.world;
    SurfelLightBuffer light = p_h.light;
    uint begin;
    uint end;
    surfel_cell_range(p_h, cell, begin, end);
    vec3 sum = vec3(0.0);
    float faded = 0.0;
    for (uint i = begin; i < end; i++) {
        const uint s = items.data[i];
        const SurfelWorld sw = world.data[s];
        const float w = surfel_weight_visible(p_h, s, sw, p_world, p_n);
        if (w <= 0.0) continue;
        const float wf = w * max(sw.fade, SURFEL_FADE_FLOOR);
        sum += (g_surfel_bounce ? light.data[s].fast : light.data[s].slow) * wf;
        faded += wf;
        r_weight += w;
    }
    return r_weight > SURFEL_MIN_WEIGHT ? sum / faded : vec3(0.0);
}

float surfel_coverage(float p_weight) {
    return clamp(p_weight / SURFEL_FULL_WEIGHT, 0.0, 1.0);
}

vec3 surfel_nearby(SurfelHeader p_h, vec3 p_world, vec3 p_n, vec3 p_default) {
    uint cascade;
    uint cell;
    if (!surfel_cell_at(p_h, p_world, cascade, cell)) return p_default;
    SurfelUintBuffer items = p_h.cell_items;
    SurfelWorldBuffer world = p_h.world;
    SurfelLightBuffer light = p_h.light;
    uint begin;
    uint end;
    surfel_cell_range(p_h, cell, begin, end);
    vec3 sum = vec3(0.0);
    float sum_w = 0.0;
    for (uint i = begin; i < end; i++) {
        const uint s = items.data[i];
        const SurfelWorld sw = world.data[s];
        const float nd = max(dot(p_n, surfel_unpack_normal(sw.normal)), 0.0);
        if (nd <= 0.0) continue;
        const vec3 d = p_world - sw.position;
        const float r = sw.radius * SURFEL_BLEND;
        const float w = nd * nd / (1.0 + dot(d, d) / (r * r)) * surfel_visibility(p_h, s, sw, p_world);
        sum += (g_surfel_bounce ? light.data[s].fast : light.data[s].slow) * w;
        sum_w += w;
    }
    return sum_w > SURFEL_MIN_WEIGHT ? sum / sum_w : p_default;
}

vec3 surfel_lighting(SurfelHeader p_h, vec3 p_world, vec3 p_n, vec3 p_default, out float r_weight) {
    const vec3 gathered = surfel_irradiance(p_h, p_world, p_n, r_weight);
    const float coverage = surfel_coverage(r_weight);
    if (coverage >= 1.0) return gathered;
    return mix(surfel_nearby(p_h, p_world, p_n, p_default), gathered, coverage);
}

#endif
