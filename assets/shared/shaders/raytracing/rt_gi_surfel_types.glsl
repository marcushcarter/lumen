#ifndef RT_GI_SURFEL_TYPES_GLSL
#define RT_GI_SURFEL_TYPES_GLSL

const uint SURFEL_LIFETIME = 120u;
const uint SURFEL_LIFETIME_PRESSURE = 30u;
const uint SURFEL_STALE = 30u;
const uint SURFEL_NONE = 0xFFFFFFFFu;
const uint SURFEL_CELL_SLOTS = 16u;
const uint SURFEL_GUIDE_SIZE = 6u;
const uint SURFEL_GUIDE_CELLS = SURFEL_GUIDE_SIZE * SURFEL_GUIDE_SIZE;
const float SURFEL_HISTORY = 32.0;

struct Surfel {
    vec3 position;
    float radius;
    vec3 normal;
    float cell;
    vec3 mean;
    float count;
    vec3 short_mean;
    float variance;
    vec3 ray_dir;
    float ray_t;
    float ray_luma;
    uint last_used;
    uint last_updated;
    uint last_seen;
    uint phase;
    uint entity;
    uint bone;
    uint listed;
    uint guide[SURFEL_GUIDE_CELLS / 2u];
    vec3 local_position;
    float vbbr;
    vec3 local_normal;
    float inconsistency;
};

float surfel_rel_error(float p_variance, float p_count, vec3 p_mean) {
    const float luma = dot(p_mean, vec3(0.2126, 0.7152, 0.0722));
    return sqrt(max(p_variance, 0.0) / max(p_count, 1.0)) / max(luma, 0.01);
}

struct SurfelCell {
    uint ids[SURFEL_CELL_SLOTS];
    uint spawn_frame;
    uint _pad0;
    uint _pad1;
    uint _pad2;
};

layout(buffer_reference, scalar) buffer SurfelKeyBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer SurfelCellBuffer { SurfelCell data[]; };
layout(buffer_reference, scalar) buffer SurfelEntryBuffer { Surfel data[]; };
layout(buffer_reference, scalar) buffer SurfelFreeBuffer { int top; uint data[]; };
layout(buffer_reference, scalar) buffer SurfelListBuffer { uint data[]; };
layout(buffer_reference, scalar) buffer SurfelStatsBuffer { uint spawned; uint evicted; };
layout(buffer_reference, scalar) buffer SurfelEntityBuffer { uvec4 data[]; };

layout(buffer_reference, scalar) readonly buffer SurfelCacheBuffer {
    SurfelKeyBuffer keys;
    SurfelCellBuffer cells;
    SurfelEntryBuffer entries;
    SurfelFreeBuffer free;
    SurfelListBuffer list;
    SurfelStatsBuffer stats;
    SurfelEntityBuffer entity_map;
    uint cell_mask;
    uint capacity;
    uint budget;
    uint entity_capacity;
};

uint surfel_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

#endif
