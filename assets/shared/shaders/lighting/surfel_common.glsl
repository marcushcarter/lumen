#ifndef SURFEL_COMMON_GLSL
#define SURFEL_COMMON_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint SURFEL_CAPACITY = 32768u;
const uint SURFEL_TILE = 16u;
const uint SURFEL_MAX_TILES = 32768u;
const uint SURFEL_TILE_SLOTS = 1048576u;
const uint SURFEL_TILE_OFFSETS = SURFEL_MAX_TILES;
const uint SURFEL_TILE_SLOT_BASE = 2u * SURFEL_MAX_TILES;
const uint SURFEL_CHUNK = 64u;
const float SURFEL_MIN_RADIUS = 0.01;
const float SURFEL_SCREEN_RADIUS = 0.1;
const float SURFEL_GRAZING_MIN = 0.5;
const float SURFEL_NORMAL_MIN = 0.5;
const uint SURFEL_NONE = 0xFFFFFFFFu;
const uint SURFEL_WORLD = 0xFFFFFFFEu;
const float SURFEL_NEW_SAMPLES = 64.0;
const float SURFEL_BLACK_PRIOR = 4.0;
const float SURFEL_NEED_MAX = 32.0;
const float SURFEL_NEED_SCALE = 64.0;
const float SURFEL_MAX_RAYS = 16.0;
const float SURFEL_HISTORY_MIN = 4.0;
const float SURFEL_HISTORY_MAX = 192.0;
const float SURFEL_METALLIC_MAX = 0.99;

const float SURFEL_FAST_SAMPLES = 8.0;
const uint SURFEL_RAY_CAPACITY = 16384u;
const uint SURFEL_RAY_COUNT_BITS = 5u;
const uint SURFEL_RANGE_OFFSET_BITS = 14u;
const uint SURFEL_RANGE_SHARE_SHIFT = SURFEL_RANGE_OFFSET_BITS + SURFEL_RAY_COUNT_BITS;
const float SURFEL_SHARE_SCALE = 256.0;

uint surfel_range_count(uint p_range) {
    return (p_range >> SURFEL_RANGE_OFFSET_BITS) & ((1u << SURFEL_RAY_COUNT_BITS) - 1u);
}
const uint SURFEL_PIXEL_STRIDE = 9u;
const float SURFEL_PIXEL_SH_SCALE = 256.0;
const float SURFEL_PIXEL_SCALE = 1024.0;
const float SURFEL_PIXEL_COUNT_SCALE = 1024.0;
const float SURFEL_PIXEL_L2_SCALE = 256.0;
const float SURFEL_FAST_FRAMES = 4.0;

float surfel_luminance(vec3 p_rgb) {
    return dot(p_rgb, vec3(0.2126, 0.7152, 0.0722));
}

float surfel_variance(vec4 p_irradiance, vec4 p_moments) {
    const float l = surfel_luminance(p_irradiance.rgb);
    return max(p_moments.w - l * l, 0.0);
}

float surfel_need(vec4 p_irradiance) {
    const float samples = max(p_irradiance.w, 0.0);
    return 1.0 + (SURFEL_NEED_MAX - 1.0) * clamp(1.0 - samples / SURFEL_NEW_SAMPLES, 0.0, 1.0);
}
const float SURFEL_INHERITED_SAMPLES = 8.0;
const float SURFEL_FULL_WEIGHT = 0.5;
const float SURFEL_LIVE = 1.0;
const float SURFEL_RETIRING = 2.0;

float surfel_tag(float p_state, bool p_skinned) {
    return p_skinned ? -p_state : p_state;
}

bool surfel_tag_skinned(float p_tag) {
    return p_tag < 0.0;
}

struct Surfel {
    vec4 position_radius;
    vec4 normal_valid;
};

struct SurfelAnchor {
    vec3 position;
    float radius;
    vec3 normal;
    uint entity;
    uvec2 joints;
    uint weights;
    uint mesh;
    uint seen;
    uint retired;
    uint _pad1;
    uint _pad2;
};

layout(buffer_reference, scalar) buffer SurfelBuffer {
    Surfel data[];
};

layout(buffer_reference, scalar) buffer SurfelAnchorBuffer {
    SurfelAnchor data[];
};

layout(buffer_reference, scalar) buffer SurfelPoolBuffer {
    int free_top;
    uint need_sum;
    uint live_count;
    uint _pad0;
    uint free_list[];
};

layout(buffer_reference, scalar) readonly buffer SurfelEntityBuffer {
    uint count;
    uint data[];
};

layout(buffer_reference, scalar) buffer SurfelIrradianceBuffer {
    vec4 data[];
};

layout(buffer_reference, scalar) buffer SurfelRayBuffer {
    uint count;
    uint _pad0;
    uint _pad1;
    uint _pad2;
    uint entries[SURFEL_RAY_CAPACITY];
    vec4 results[SURFEL_RAY_CAPACITY];
};

layout(buffer_reference, scalar) buffer SurfelPixelBuffer {
    uint data[];
};

layout(buffer_reference, scalar) buffer SurfelTileBuffer {
    uint data[];
};

const uint SURFEL_AMBIENT_BASE = SURFEL_TILE_SLOT_BASE + SURFEL_TILE_SLOTS;
const uint SURFEL_AMBIENT_SIZE = 24u;
const float SURFEL_AMBIENT_SCALE = 1024.0;


float surfel_ambient_weight(vec3 p_n, uint p_bin) {
    const float c = (p_bin & 1u) == 0u ? p_n[p_bin >> 1u] : -p_n[p_bin >> 1u];
    const float f = max(c, 0.0);
    return f * f;
}

vec3 surfel_ambient(SurfelTileBuffer p_tiles, vec3 p_n) {
    vec3 num = vec3(0.0);
    float den = 0.0;
    vec3 all_rgb = vec3(0.0);
    float all_w = 0.0;
    for (uint i = 0u; i < 6u; i++) {
        const uint base = SURFEL_AMBIENT_BASE + i * 4u;
        const float w = float(p_tiles.data[base + 3u]);
        if (w <= 0.0) continue;
        const vec3 rgb = vec3(float(p_tiles.data[base]), float(p_tiles.data[base + 1u]), float(p_tiles.data[base + 2u]));
        const float f = surfel_ambient_weight(p_n, i);
        num += rgb / w * f;
        den += f;
        all_rgb += rgb;
        all_w += w;
    }
    if (den > 1e-4) return num / den;
    return all_w > 0.0 ? all_rgb / all_w : vec3(0.0);
}

layout(buffer_reference, scalar) buffer SurfelListBuffer {
    uint data[];
};

float surfel_radius(vec3 p_position, vec3 p_normal, vec3 p_eye, float p_tan_half_fov) {
    const vec3 to_eye = p_eye - p_position;
    const float dist = length(to_eye);
    const float facing = max(abs(dot(p_normal, to_eye / max(dist, 1e-6))), SURFEL_GRAZING_MIN);
    return max(SURFEL_MIN_RADIUS, dist * p_tan_half_fov * SURFEL_SCREEN_RADIUS / sqrt(facing));
}

uint surfel_tile_count(SurfelTileBuffer p_tiles, uint p_tile) {
    return p_tiles.data[p_tile];
}

uint surfel_tile_start(SurfelTileBuffer p_tiles, uint p_tile) {
    return p_tiles.data[SURFEL_TILE_OFFSETS + p_tile] - p_tiles.data[p_tile];
}

float surfel_coverage(vec4 p_position_radius, vec3 p_surfel_normal, vec3 p_position, vec3 p_normal) {
    const vec3 d = p_position - p_position_radius.xyz;
    const float r = p_position_radius.w;
    const float dist2 = dot(d, d);
    const float n_dot = dot(p_normal, p_surfel_normal);
    if (r <= 0.0 || dist2 >= r * r || n_dot <= 0.0) return 0.0;
    return smoothstep(0.0, 1.0, clamp(n_dot, 0.0, 1.0) * clamp(1.0 - sqrt(dist2) / r, 0.0, 1.0));
}

bool surfel_covers(Surfel p_surfel, vec3 p_position, vec3 p_normal, float p_scale) {
    const vec3 d = p_position - p_surfel.position_radius.xyz;
    const float r = p_surfel.position_radius.w * p_scale;
    return p_surfel.normal_valid.w != 0.0 && dot(d, d) < r * r && dot(p_normal, p_surfel.normal_valid.xyz) > SURFEL_NORMAL_MIN;
}

uint surfel_hash(uint p_x) {
    p_x ^= p_x >> 16u;
    p_x *= 0x7feb352du;
    p_x ^= p_x >> 15u;
    p_x *= 0x846ca68bu;
    p_x ^= p_x >> 16u;
    return p_x;
}

const float SURFEL_PI = 3.14159265359;
const vec2 SURFEL_R2 = vec2(0.7548776662, 0.5698402910);
const float SURFEL_SH_Y0 = 0.282095;
const float SURFEL_SH_Y1 = 0.488603;
const float SURFEL_SH_E0 = 0.886227;
const float SURFEL_SH_E1 = 1.023327;
const float SURFEL_SH_COS_MIN = 0.1;
const float SURFEL_SH_RATIO_MAX = 2.0;

vec3 surfel_cosine_dir(vec3 p_n, float p_u, float p_v) {
    const float r = sqrt(p_u);
    const float phi = 2.0 * SURFEL_PI * p_v;
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + p_n * sqrt(max(1.0 - p_u, 0.0)));
}

const uvec2 SURFEL_R2_FIXED = uvec2(3242174889u, 2447445413u);
const uint SURFEL_RAY_SEQUENCE_STRIDE = 32u;

vec3 surfel_ray_dir(uint p_index, vec3 p_normal, uint p_frame, uint p_ray) {
    const uint n = p_frame * SURFEL_RAY_SEQUENCE_STRIDE + p_ray;
    const uvec2 q = uvec2(surfel_hash(p_index * 7919u), surfel_hash(p_index * 104729u + 1u)) + SURFEL_R2_FIXED * n;
    const vec2 u = vec2(q >> 8u) * (1.0 / 16777216.0);
    return surfel_cosine_dir(p_normal, u.x, u.y);
}

vec4 surfel_sh_sample(float p_luminance, vec3 p_dir, vec3 p_normal) {
    const float w = SURFEL_PI / max(dot(p_dir, p_normal), SURFEL_SH_COS_MIN);
    return vec4(p_luminance * SURFEL_SH_Y0 * w, p_luminance * SURFEL_SH_Y1 * w * p_dir);
}

float surfel_sh_ratio(vec4 p_sh, vec3 p_normal, vec3 p_surfel_normal) {
    if (p_sh.x <= 1e-6 || any(isnan(p_sh)) || any(isinf(p_sh))) return 1.0;
    const float base = SURFEL_SH_E0 * p_sh.x + SURFEL_SH_E1 * dot(p_sh.yzw, p_surfel_normal);
    if (base <= 1e-6) return 1.0;
    const float e = SURFEL_SH_E0 * p_sh.x + SURFEL_SH_E1 * dot(p_sh.yzw, p_normal);
    return clamp(e / base, 0.0, SURFEL_SH_RATIO_MAX);
}

vec3 surfel_pixel_position(mat4 p_inv_view_proj, uvec2 p_pixel, uvec2 p_size, float p_depth) {
    const vec2 ndc = (vec2(p_pixel) + 0.5) / vec2(p_size) * 2.0 - 1.0;
    const vec4 h = p_inv_view_proj * vec4(ndc, p_depth, 1.0);
    return h.xyz / h.w;
}

vec3 surfel_cofactor_normal(mat3 p_m, vec3 p_n) {
    return normalize(cross(p_m[1], p_m[2]) * p_n.x + cross(p_m[2], p_m[0]) * p_n.y + cross(p_m[0], p_m[1]) * p_n.z);
}

const uint SURFEL_GRID_BASE = SURFEL_AMBIENT_BASE + SURFEL_AMBIENT_SIZE;
const uint SURFEL_GRID_BUCKETS = 32768u;
const uint SURFEL_GRID_CURSORS = SURFEL_GRID_BASE + SURFEL_GRID_BUCKETS;
const uint SURFEL_GRID_SLOT_BASE = SURFEL_GRID_BASE + 2u * SURFEL_GRID_BUCKETS;
const uint SURFEL_GRID_SLOTS = SURFEL_CAPACITY * 8u;
const float SURFEL_GRID_CELL_MIN = 0.05;
const int SURFEL_GRID_LEVELS = 16;
const float SURFEL_GRID_REACH_SCALE = 1.5;
const float SURFEL_GRID_REACH_MIN = 0.05;

float surfel_grid_reach(float p_radius) {
    return max(p_radius * SURFEL_GRID_REACH_SCALE, p_radius + SURFEL_GRID_REACH_MIN);
}

int surfel_grid_level(float p_reach) {
    return clamp(int(ceil(log2(max(2.0 * p_reach / SURFEL_GRID_CELL_MIN, 1.0)))), 0, SURFEL_GRID_LEVELS - 1);
}

float surfel_grid_cell(int p_level) {
    return SURFEL_GRID_CELL_MIN * exp2(float(p_level));
}

uint surfel_grid_bucket(ivec3 p_cell, int p_level) {
    const uvec3 c = uvec3(p_cell);
    return surfel_hash(c.x * 73856093u ^ c.y * 19349663u ^ c.z * 83492791u ^ uint(p_level) * 2654435761u) & (SURFEL_GRID_BUCKETS - 1u);
}

#endif
