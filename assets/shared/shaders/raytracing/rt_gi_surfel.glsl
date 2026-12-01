#ifndef RT_GI_SURFEL_GLSL
#define RT_GI_SURFEL_GLSL

const uint SURFEL_CELL_BUCKET = 8u;
const float SURFEL_SIZE_MIN = 1.0;
const float SURFEL_SIZE_SCALE = 0.05;
const float SURFEL_LEVEL_MAX = 10.0;
const float SURFEL_VALID = 4.0;
const float SURFEL_PLANE = 0.25;
const float SURFEL_NORMAL = 0.5;

float surfel_cell_size(vec3 p_position, out uint r_level) {
    const float size = max(distance(p_position, pc.camera.position.xyz) * SURFEL_SIZE_SCALE, SURFEL_SIZE_MIN);
    r_level = uint(clamp(ceil(log2(size / SURFEL_SIZE_MIN) - 1e-3), 0.0, SURFEL_LEVEL_MAX));
    return SURFEL_SIZE_MIN * exp2(float(r_level));
}

uint surfel_level_of(float p_cell) {
    return uint(round(log2(p_cell / SURFEL_SIZE_MIN)));
}

uint surfel_axis(vec3 p_normal) {
    const vec3 a = abs(p_normal);
    if (a.x >= a.y && a.x >= a.z) return p_normal.x >= 0.0 ? 0u : 1u;
    if (a.y >= a.z) return p_normal.y >= 0.0 ? 2u : 3u;
    return p_normal.z >= 0.0 ? 4u : 5u;
}

uint surfel_key(ivec3 p_cell, uint p_level, uint p_axis) {
    const uint h = surfel_hash(uint(p_cell.x) * 73856093u ^ surfel_hash(uint(p_cell.y) * 19349663u ^ surfel_hash(uint(p_cell.z) * 83492791u ^ ((p_level << 3u) | p_axis))));
    return max(h, 1u);
}

uint surfel_home_key(vec3 p_position, vec3 p_normal, out float r_cell, out uint r_level, out uint r_axis) {
    r_cell = surfel_cell_size(p_position, r_level);
    r_axis = surfel_axis(p_normal);
    return surfel_key(ivec3(floor(p_position / r_cell)), r_level, r_axis);
}

uint surfel_cell_home(uint p_key) {
    return (surfel_hash(p_key ^ 0x68bc21ebu) & pc.surfel_cache.cell_mask) * SURFEL_CELL_BUCKET;
}

int surfel_cell_find(uint p_key) {
    const uint base = surfel_cell_home(p_key);
    SurfelKeyBuffer keys = pc.surfel_cache.keys;
    for (uint i = 0u; i < SURFEL_CELL_BUCKET; i++) {
        if (keys.data[base + i] == p_key) return int(base + i);
    }
    return -1;
}

float surfel_weight(uint p_id, vec3 p_position, vec3 p_normal, out float r_q) {
    r_q = 1.0;
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    const float radius = entries.data[p_id].radius;
    if (radius <= 0.0) return 0.0;
    const vec3 sn = entries.data[p_id].normal;
    const float facing = dot(sn, p_normal);
    if (facing < SURFEL_NORMAL) return 0.0;
    const vec3 d = p_position - entries.data[p_id].position;
    if (abs(dot(sn, d)) > radius * SURFEL_PLANE) return 0.0;
    r_q = dot(d, d) / (radius * radius);
    if (r_q >= 1.0) return 0.0;
    const float f = 1.0 - r_q;
    return f * f * facing;
}

#ifndef SURFEL_READ_ONLY
int surfel_cell_get(uint p_key) {
    const int found = surfel_cell_find(p_key);
    if (found >= 0) return found;
    const uint base = surfel_cell_home(p_key);
    SurfelKeyBuffer keys = pc.surfel_cache.keys;
    for (uint i = 0u; i < SURFEL_CELL_BUCKET; i++) {
        const uint prev = atomicCompSwap(keys.data[base + i], 0u, p_key);
        if (prev == 0u || prev == p_key) return int(base + i);
    }
    return -1;
}

void surfel_append(uint p_id) {
    SurfelListBuffer list = pc.surfel_cache.list;
    const uint n = atomicAdd(list.data[3], 1u);
    list.data[4u + n] = p_id;
    if ((n & 63u) == 0u && n < pc.surfel_cache.budget) atomicMax(list.data[0], n / 64u + 1u);
}

void surfel_list_for(uint p_id, uint p_update_frame) {
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    if (entries.data[p_id].listed == p_update_frame) return;
    if (atomicExchange(entries.data[p_id].listed, p_update_frame) == p_update_frame) return;
    surfel_append(p_id);
}

void surfel_touch(uint p_id) {
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    if (entries.data[p_id].last_used != pc.frame) entries.data[p_id].last_used = pc.frame;
    surfel_list_for(p_id, pc.frame + 1u);
}

bool surfel_cell_has_room(int p_cell) {
    SurfelCellBuffer cells = pc.surfel_cache.cells;
    for (uint s = 0u; s < SURFEL_CELL_SLOTS; s++) {
        if (cells.data[p_cell].ids[s] == SURFEL_NONE) return true;
    }
    return false;
}

void surfel_cells_insert(uint p_id, vec3 p_position, float p_radius, float p_cell, uint p_level, uint p_axis) {
    SurfelCellBuffer cells = pc.surfel_cache.cells;
    const ivec3 lo = ivec3(floor((p_position - p_radius) / p_cell));
    const ivec3 hi = ivec3(floor((p_position + p_radius) / p_cell));
    for (int z = lo.z; z <= hi.z; z++) {
        for (int y = lo.y; y <= hi.y; y++) {
            for (int x = lo.x; x <= hi.x; x++) {
                const int c = surfel_cell_get(surfel_key(ivec3(x, y, z), p_level, p_axis));
                if (c < 0) continue;
                for (uint s = 0u; s < SURFEL_CELL_SLOTS; s++) {
                    if (atomicCompSwap(cells.data[c].ids[s], SURFEL_NONE, p_id) == SURFEL_NONE) break;
                }
            }
        }
    }
}

void surfel_cells_remove(uint p_id, vec3 p_position, float p_radius, float p_cell, uint p_level, uint p_axis) {
    SurfelCellBuffer cells = pc.surfel_cache.cells;
    const ivec3 lo = ivec3(floor((p_position - p_radius) / p_cell));
    const ivec3 hi = ivec3(floor((p_position + p_radius) / p_cell));
    for (int z = lo.z; z <= hi.z; z++) {
        for (int y = lo.y; y <= hi.y; y++) {
            for (int x = lo.x; x <= hi.x; x++) {
                const int c = surfel_cell_find(surfel_key(ivec3(x, y, z), p_level, p_axis));
                if (c < 0) continue;
                for (uint s = 0u; s < SURFEL_CELL_SLOTS; s++) atomicCompSwap(cells.data[c].ids[s], p_id, SURFEL_NONE);
            }
        }
    }
}

int surfel_spawn(vec3 p_position, vec3 p_normal, float p_cell, uint p_level, uint p_axis, uint p_key, uint p_entity, uint p_bone, vec3 p_local_position, vec3 p_local_normal) {
    const int home = surfel_cell_get(p_key);
    if (home < 0 || !surfel_cell_has_room(home)) return -1;
    SurfelCellBuffer cells = pc.surfel_cache.cells;
    if (atomicExchange(cells.data[home].spawn_frame, pc.frame) == pc.frame) return -1;
    SurfelFreeBuffer free_list = pc.surfel_cache.free;
    const int top = atomicAdd(free_list.top, -1);
    if (top <= 0) {
        atomicAdd(free_list.top, 1);
        return -1;
    }
    const uint id = free_list.data[top - 1];
    SurfelStatsBuffer stats = pc.surfel_cache.stats;
    atomicAdd(stats.spawned, 1u);
    const float radius = p_cell * 0.5;
    const uint one = packHalf2x16(vec2(1.0));
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    entries.data[id] = Surfel(p_position, radius, p_normal, p_cell, vec3(0.0), 0.0, vec3(0.0), 0.0, p_normal, 0.0, 0.0, pc.frame - 1u, 0u, pc.frame, 0u, p_entity, p_bone, 0u, uint[18](one, one, one, one, one, one, one, one, one, one, one, one, one, one, one, one, one, one), p_local_position, 1.0, p_local_normal, 0.0);
    surfel_cells_insert(id, p_position, radius, p_cell, p_level, p_axis);
    return int(id);
}

bool surfel_lookup(vec3 p_position, vec3 p_normal, bool p_may_spawn, out vec3 r_radiance) {
    r_radiance = vec3(0.0);
    float cell;
    uint level, axis;
    const uint key = surfel_home_key(p_position, p_normal, cell, level, axis);
    const int c = surfel_cell_find(key);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    float coverage = 0.0;
    if (c >= 0) {
        SurfelCellBuffer cells = pc.surfel_cache.cells;
        SurfelEntryBuffer entries = pc.surfel_cache.entries;
        for (uint s = 0u; s < SURFEL_CELL_SLOTS; s++) {
            const uint id = cells.data[c].ids[s];
            if (id == SURFEL_NONE) continue;
            float q;
            const float w = surfel_weight(id, p_position, p_normal, q);
            if (w <= 0.0) continue;
            coverage += w;
            surfel_touch(id);
            if (entries.data[id].count < SURFEL_VALID) continue;
            sum += entries.data[id].mean * w;
            weight += w;
        }
    }
    if (p_may_spawn && coverage <= 0.0) {
        const int id = surfel_spawn(p_position, p_normal, cell, level, axis, key, SURFEL_NONE, SURFEL_NONE, p_position, p_normal);
        if (id >= 0) surfel_touch(uint(id));
    }
    if (weight <= 1e-4) return false;
    r_radiance = sum / weight;
    return true;
}
#endif

#endif
