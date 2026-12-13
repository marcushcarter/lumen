#ifndef GI_TILES_GLSL
#define GI_TILES_GLSL

layout(buffer_reference, scalar) buffer GiTileBuffer {
    float data[];
};

const uint GI_TILE_HALF = 16u;
const uint GI_TILE_CLUSTERS = 8u;
const uint GI_TILE_SUMS = 26u;
const uint GI_TILE_COUNT = 0u;
const uint GI_TILE_XTX = 1u;
const uint GI_TILE_XTY = 11u;
const uint GI_TILE_POS = 23u;
const uint GI_TILE_COEF = 26u;
const uint GI_TILE_RECORD = 38u;
const uint GI_TILE_HEADER = 2u;
const uint GI_TILE_STRIDE = GI_TILE_HEADER + GI_TILE_CLUSTERS * GI_TILE_RECORD;
const float GI_TILE_COUNT_MIN = 0.5;
const float GI_TILE_GAP_RELATIVE = 0.1;
const float GI_TILE_GAP_MIN = 0.25;
const float GI_TILE_COUNT_FULL = 8.0;

uint gi_tile_base(uvec2 p_tile, uvec2 p_tiles) {
    return (p_tile.y * p_tiles.x + p_tile.x) * GI_TILE_STRIDE;
}

uint gi_tile_record(uint p_base, uint p_cluster) {
    return p_base + GI_TILE_HEADER + p_cluster * GI_TILE_RECORD;
}

uint gi_tile_bin(float p_distance, float p_lo, float p_hi) {
    if (p_hi <= p_lo * 1.0001) return 0u;
    const float t = (log(max(p_distance, 1e-3)) - log(p_lo)) / (log(p_hi) - log(p_lo));
    return uint(clamp(int(t * float(GI_TILE_CLUSTERS)), 0, int(GI_TILE_CLUSTERS) - 1));
}

int gi_tile_pick(GiTileBuffer p_buf, uint p_base, float p_distance) {
    const float lo = p_buf.data[p_base];
    const float hi = p_buf.data[p_base + 1u];
    if (hi < lo) return -1;
    const int bin = int(gi_tile_bin(p_distance, lo, hi));
    for (int o = 0; o < int(GI_TILE_CLUSTERS); o++) {
        for (int s = -1; s <= 1; s += 2) {
            const int c = bin + o * s;
            if (c < 0 || c >= int(GI_TILE_CLUSTERS)) continue;
            if (p_buf.data[gi_tile_record(p_base, uint(c)) + GI_TILE_COUNT] >= GI_TILE_COUNT_MIN) return c;
            if (o == 0) break;
        }
    }
    return -1;
}

vec3 gi_tile_eval(GiTileBuffer p_buf, uint p_record, vec3 p_dir, float p_band1) {
    const uint c = p_record + GI_TILE_COEF;
    const vec3 a = vec3(p_buf.data[c], p_buf.data[c + 1u], p_buf.data[c + 2u]);
    const vec3 bx = vec3(p_buf.data[c + 3u], p_buf.data[c + 4u], p_buf.data[c + 5u]);
    const vec3 by = vec3(p_buf.data[c + 6u], p_buf.data[c + 7u], p_buf.data[c + 8u]);
    const vec3 bz = vec3(p_buf.data[c + 9u], p_buf.data[c + 10u], p_buf.data[c + 11u]);
    return max(a + p_band1 * (bx * p_dir.x + by * p_dir.y + bz * p_dir.z), vec3(0.0));
}

vec3 gi_tile_mean_position(GiTileBuffer p_buf, uint p_record) {
    const float n = max(p_buf.data[p_record + GI_TILE_COUNT], 1e-6);
    return vec3(p_buf.data[p_record + GI_TILE_POS], p_buf.data[p_record + GI_TILE_POS + 1u], p_buf.data[p_record + GI_TILE_POS + 2u]) / n;
}

bool gi_tile_sample(GiTileBuffer p_buf, uvec2 p_tiles, vec2 p_tile_coord, vec3 p_eye, vec3 p_world, vec3 p_dir, float p_band1, out vec3 r_value) {
    r_value = vec3(0.0);
    const float d = distance(p_eye, p_world);
    const float tolerance = d * GI_TILE_GAP_RELATIVE + GI_TILE_GAP_MIN;
    const ivec2 base = ivec2(floor(p_tile_coord));
    const vec2 f = p_tile_coord - vec2(base);
    vec3 sum = vec3(0.0);
    float wsum = 0.0;
    for (int k = 0; k < 4; k++) {
        const ivec2 o = ivec2(k & 1, k >> 1);
        const ivec2 t = clamp(base + o, ivec2(0), ivec2(p_tiles) - 1);
        const uint tb = gi_tile_base(uvec2(t), p_tiles);
        const int c = gi_tile_pick(p_buf, tb, d);
        if (c < 0) continue;
        const uint rec = gi_tile_record(tb, uint(c));
        const float gap = abs(distance(gi_tile_mean_position(p_buf, rec), p_eye) - d);
        const vec2 b = mix(1.0 - f, f, vec2(o));
        const float count = p_buf.data[rec + GI_TILE_COUNT];
        const float w = b.x * b.y * exp(-gap / tolerance) * smoothstep(GI_TILE_COUNT_MIN, GI_TILE_COUNT_FULL, count) + 1e-6;
        sum += gi_tile_eval(p_buf, rec, p_dir, p_band1) * w;
        wsum += w;
    }
    if (wsum <= 0.0) return false;
    r_value = sum / wsum;
    return true;
}

#endif
