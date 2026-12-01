#extension GL_EXT_buffer_reference : require
#extension GL_EXT_buffer_reference_uvec2 : require
#extension GL_EXT_scalar_block_layout : require
#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require
#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_samplerless_texture_functions : require
#ifdef RT_HARDWARE
#extension GL_EXT_ray_query : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#endif

#include "common/geometry.glsl"
#include "common/camera.glsl"
#include "common/direct_light.glsl"
#include "common/gbuffer.glsl"
#include "common/color.glsl"
#include "common/sky.glsl"
#include "common/terrain.glsl"
#include "raytracing/rt_common.glsl"
#include "raytracing/rt_gi_common.glsl"
#include "raytracing/rt_gi_surfel_types.glsl"
#include "lighting/sun_receiver_common.glsl"

layout(local_size_x = 64) in;

layout(set = 0, binding = 0) uniform texture2D u_textures[];
layout(set = 0, binding = 2) uniform sampler u_samplers[];
layout(set = 0, binding = 2) uniform samplerShadow u_shadow_samplers[];

layout(push_constant, scalar) uniform Push {
    RtSceneBuffer scene;
    CameraBuffer camera;
    DirectLightBuffer light;
    GeometryBuffer geometry;
    TerrainBuffer terrain;
    SunReceiverBuffer receivers;
    SurfelCacheBuffer surfel_cache;
    uint cascade_index[2];
    uint shadow_sampler_index;
    uint sampler_index;
    uint frame;
    uint player_shadow_index;
} pc;

#include "raytracing/rt_trace.glsl"
#include "raytracing/rt_gi_sun.glsl"
#define SURFEL_READ_ONLY
#include "raytracing/rt_gi_surfel.glsl"

const vec2 R2 = vec2(0.7548776662, 0.5698402910);
const float SELF_HIT_SCALE = 3.0;
const uint RESET_RAYS = 4u;
const uint MAX_RAYS = 3u;
const uint YOUNG_RAYS = 2u;
const float YOUNG_COUNT = 8.0;
const float SHORT_WINDOW = 0.08;
const float VARIANCE_FLOOR = 1e-5;
const float FIREFLY_OFFSET = 0.1;
const float FIREFLY_SIGMAS = 8.0;
const float INCONSISTENCY_BLEND = 0.08;
const float VBBR_BLEND = 0.1;
const float VBBR_MIN = 1.0 / 32.0;
const float CATCH_UP_MIN = 1.0 / 256.0;
const float COUNT_MAX = 256.0;
const float INCONSISTENT_DROP = 1.0;
const float VARIANCE_RAYS = 10.0;
const float DORMANT_REL = 0.05;
const float DORMANT_COUNT = 32.0;
const float MOVED_REL = 0.2;
const float MOVED_ABS = 0.1;
const float RELIT_REL = 0.25;
const float RELIT_ABS = 0.01;
const float GUIDE_ALPHA = 0.25;
const float GUIDE_CHANCE = 0.75;
const float SHARE_WEIGHT = 0.5;
const float QUARTER_PI = 0.78539816339;

vec3 surfel_ray(vec3 p_position, vec3 p_normal, vec3 p_dir, out float r_t) {
    const vec3 to_sun = -pc.light.direction;
    const float bias = RAY_BIAS + RAY_BIAS_DISTANCE * distance(p_position, pc.camera.position.xyz);
    const vec3 origin = p_position + p_normal * bias;
    const float tmin = ray_tmin(p_position);
    r_t = RAY_FAR;
    RtHit hit;
    if (!trace_min(origin, p_dir, tmin, RAY_FAR, false, hit)) return gi_clamp_luminance(sky_radiance(p_dir, to_sun, pc.light.angular_radius, false));
    Surface s = surface(origin, p_dir, hit);
    if (s.back && hit.t < tmin * SELF_HIT_SCALE) {
        const vec3 retry = s.position + p_dir * tmin;
        if (!trace_min(retry, p_dir, 0.0, RAY_FAR, false, hit)) return gi_clamp_luminance(sky_radiance(p_dir, to_sun, pc.light.angular_radius, false));
        s = surface(retry, p_dir, hit);
    }
    r_t = distance(origin, s.position);
    if (s.back) return vec3(0.0);
    return gi_clamp_luminance(sun_light_gi(s.position, s.normal, s.albedo));
}

void tangent_frame(vec3 p_n, out vec3 r_t, out vec3 r_b) {
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    r_t = normalize(cross(up, p_n));
    r_b = cross(p_n, r_t);
}

vec3 uv_to_dir(vec2 p_uv, vec3 p_n) {
    const vec2 a = p_uv * 2.0 - 1.0;
    vec2 d = vec2(0.0);
    if (a.x != 0.0 || a.y != 0.0) {
        float r, phi;
        if (abs(a.x) > abs(a.y)) {
            r = a.x;
            phi = QUARTER_PI * (a.y / a.x);
        } else {
            r = a.y;
            phi = 2.0 * QUARTER_PI - QUARTER_PI * (a.x / a.y);
        }
        d = r * vec2(cos(phi), sin(phi));
    }
    vec3 t, b;
    tangent_frame(p_n, t, b);
    return normalize(t * d.x + b * d.y + p_n * sqrt(max(1.0 - dot(d, d), 0.0)));
}

vec2 dir_to_uv(vec3 p_dir, vec3 p_n) {
    vec3 t, b;
    tangent_frame(p_n, t, b);
    const vec2 d = vec2(dot(p_dir, t), dot(p_dir, b));
    const float r = min(length(d), 1.0);
    float phi = atan(d.y, d.x);
    if (phi < -QUARTER_PI) phi += 8.0 * QUARTER_PI;
    vec2 a;
    if (phi < QUARTER_PI) a = vec2(r, r * phi / QUARTER_PI);
    else if (phi < 3.0 * QUARTER_PI) a = vec2(r * (2.0 * QUARTER_PI - phi) / QUARTER_PI, r);
    else if (phi < 5.0 * QUARTER_PI) a = vec2(-r, r * (4.0 * QUARTER_PI - phi) / QUARTER_PI);
    else a = vec2(-r * (6.0 * QUARTER_PI - phi) / QUARTER_PI, -r);
    return clamp(a * 0.5 + 0.5, vec2(0.0), vec2(0.99999));
}

float guide_get(Surfel p_s, uint p_cell) {
    const vec2 h = unpackHalf2x16(p_s.guide[p_cell >> 1u]);
    return (p_cell & 1u) == 0u ? h.x : h.y;
}

void guide_set(inout Surfel r_s, uint p_cell, float p_value) {
    vec2 h = unpackHalf2x16(r_s.guide[p_cell >> 1u]);
    if ((p_cell & 1u) == 0u) h.x = p_value;
    else h.y = p_value;
    r_s.guide[p_cell >> 1u] = packHalf2x16(h);
}

float guide_total(Surfel p_s) {
    float total = 0.0;
    for (uint c = 0u; c < SURFEL_GUIDE_CELLS; c++) total += guide_get(p_s, c);
    return total;
}

uint guide_cell(vec2 p_uv) {
    const uvec2 c = min(uvec2(p_uv * float(SURFEL_GUIDE_SIZE)), uvec2(SURFEL_GUIDE_SIZE - 1u));
    return c.y * SURFEL_GUIDE_SIZE + c.x;
}

float guide_pdf(Surfel p_s, float p_total, uint p_cell) {
    if (p_total <= 1e-6) return 1.0;
    return (1.0 - GUIDE_CHANCE) + GUIDE_CHANCE * float(SURFEL_GUIDE_CELLS) * guide_get(p_s, p_cell) / p_total;
}

vec2 guide_sample(Surfel p_s, float p_total, uint p_slot, uint p_k, inout uint r_seed) {
    const uint h = surfel_hash(p_slot * 9781u + 1u);
    const vec2 offset = vec2(float(h & 0xFFFFu), float(h >> 16u)) * (1.0 / 65536.0);
    const vec2 u = fract(offset + float((pc.frame * RESET_RAYS + p_k) & 0xFFFFu) * R2);
    if (p_total <= 1e-6 || rand(r_seed) >= GUIDE_CHANCE) return u;
    float target = rand(r_seed) * p_total;
    uint cell = SURFEL_GUIDE_CELLS - 1u;
    for (uint c = 0u; c < SURFEL_GUIDE_CELLS; c++) {
        target -= guide_get(p_s, c);
        if (target <= 0.0) {
            cell = c;
            break;
        }
    }
    return (vec2(float(cell % SURFEL_GUIDE_SIZE), float(cell / SURFEL_GUIDE_SIZE)) + u) / float(SURFEL_GUIDE_SIZE);
}

vec3 sample_new(inout Surfel r_s, float p_total, uint p_slot, uint p_k, inout uint r_seed) {
    const vec2 uv = guide_sample(r_s, p_total, p_slot, p_k, r_seed);
    const uint cell = guide_cell(uv);
    const float pdf = guide_pdf(r_s, p_total, cell);
    const vec3 dir = uv_to_dir(uv, r_s.normal);
    float t;
    const vec3 l = surfel_ray(r_s.position, r_s.normal, dir, t);
    const float luma = dot(l, GI_LUMA);
    r_s.ray_dir = dir;
    r_s.ray_t = t;
    r_s.ray_luma = luma;
    guide_set(r_s, cell, mix(guide_get(r_s, cell), luma, GUIDE_ALPHA));
    return l / pdf;
}

vec3 share(Surfel p_s, uint p_slot, vec3 p_x, float p_n) {
    const int c = surfel_cell_find(surfel_key(ivec3(floor(p_s.position / p_s.cell)), surfel_level_of(p_s.cell), surfel_axis(p_s.normal)));
    if (c < 0) return p_x;
    SurfelCellBuffer cells = pc.surfel_cache.cells;
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    vec3 sum = p_x * p_n;
    float weight = p_n;
    for (uint k = 0u; k < SURFEL_CELL_SLOTS; k++) {
        const uint id = cells.data[c].ids[k];
        if (id == SURFEL_NONE || id == p_slot || entries.data[id].count < SURFEL_VALID) continue;
        float q;
        const float w = surfel_weight(id, p_s.position, p_s.normal, q) * SHARE_WEIGHT;
        if (w <= 0.0) continue;
        sum += entries.data[id].mean * w;
        weight += w;
    }
    return sum / weight;
}

void msme(inout Surfel r_s, vec3 p_y, float p_n) {
    vec3 y = p_y;
    float dev = sqrt(max(VARIANCE_FLOOR, r_s.variance));
    const float y_luma = dot(y, GI_LUMA);
    const float high = FIREFLY_OFFSET + dot(r_s.short_mean, GI_LUMA) + dev * FIREFLY_SIGMAS;
    if (y_luma > high) y *= high / y_luma;
    const float delta = dot(y, GI_LUMA) - dot(r_s.short_mean, GI_LUMA);
    r_s.short_mean = mix(r_s.short_mean, y, SHORT_WINDOW);
    const float delta2 = dot(y, GI_LUMA) - dot(r_s.short_mean, GI_LUMA);
    r_s.variance = mix(r_s.variance, delta * delta2, SHORT_WINDOW * 0.5);
    dev = sqrt(max(VARIANCE_FLOOR, r_s.variance));
    const float relative_diff = abs(dot(r_s.mean, GI_LUMA) - dot(r_s.short_mean, GI_LUMA)) / dev;
    r_s.inconsistency = mix(r_s.inconsistency, relative_diff, INCONSISTENCY_BLEND);
    const float reduction = clamp(0.5 * dot(r_s.short_mean, GI_LUMA) / dev, VBBR_MIN, 1.0);
    const float catch_up = clamp(smoothstep(0.0, 1.0, relative_diff * max(0.02, r_s.inconsistency - 0.2)), CATCH_UP_MIN, 1.0) * r_s.vbbr;
    r_s.vbbr = mix(r_s.vbbr, reduction, VBBR_BLEND);
    const float blend = clamp(catch_up, 0.0, 1.0);
    r_s.mean = mix(r_s.mean, y, blend);
    r_s.count = min(r_s.count + p_n, COUNT_MAX);
    if (r_s.inconsistency > INCONSISTENT_DROP) r_s.count = min(r_s.count, max(2.0 / blend - 1.0, 1.0));
}

void main() {
    SurfelListBuffer list = pc.surfel_cache.list;
    const uint count = list.data[3];
    const uint budget = pc.surfel_cache.budget;
    const uint id = gl_GlobalInvocationID.x;
    if (id >= min(count, budget)) return;
    const uint start = count > budget ? (pc.frame * budget) % count : 0u;
    const uint slot = list.data[4u + (start + id) % count];
    SurfelEntryBuffer entries = pc.surfel_cache.entries;
    Surfel s = entries.data[slot];
    if (s.radius <= 0.0) return;

    const float rel = surfel_rel_error(s.variance, s.count, s.mean);
    const bool stale = pc.frame - s.last_updated > SURFEL_STALE;
    if (!stale && s.count >= DORMANT_COUNT && rel < DORMANT_REL && ((pc.frame + slot) & 1u) != 0u) return;

    uint seed = surfel_hash(slot ^ (pc.frame * 26699u + 7u));
    const float total = guide_total(s);
    bool reset = s.count <= 0.0;
    vec3 sum = vec3(0.0);
    float n = 0.0;
    if (!reset && (stale || (s.phase & 1u) == 0u)) {
        float t;
        const vec3 l = surfel_ray(s.position, s.normal, s.ray_dir, t);
        const float luma = dot(l, GI_LUMA);
        const bool was_miss = s.ray_t >= RAY_FAR;
        const bool is_miss = t >= RAY_FAR;
        const bool moved = was_miss != is_miss || (!is_miss && abs(t - s.ray_t) > max(s.ray_t * MOVED_REL, MOVED_ABS));
        const bool relit = abs(luma - s.ray_luma) > max(luma, s.ray_luma) * RELIT_REL + RELIT_ABS;
        reset = moved || relit;
        if (!reset) {
            sum += l / guide_pdf(s, total, guide_cell(dir_to_uv(s.ray_dir, s.normal)));
            n += 1.0;
        }
    }

    uint rays;
    if (reset) rays = RESET_RAYS;
    else if (s.count < YOUNG_COUNT || stale) rays = YOUNG_RAYS;
    else rays = 1u + uint(clamp(rel * VARIANCE_RAYS, 0.0, float(MAX_RAYS - 1u)));
    if (n > 0.0 && rays > 1u) rays -= 1u;
    else if (n > 0.0) rays = 0u;

    for (uint k = 0u; k < rays; k++) {
        sum += sample_new(s, total, slot, k, seed);
        n += 1.0;
    }

    const vec3 x = sum / max(n, 1.0);
    if (reset) {
        s.mean = x;
        s.short_mean = x;
        s.variance = 0.0;
        s.vbbr = 1.0;
        s.inconsistency = 0.0;
        s.count = n;
    } else {
        msme(s, share(s, slot, x, n), n);
    }
    entries.data[slot].mean = s.mean;
    entries.data[slot].short_mean = s.short_mean;
    entries.data[slot].variance = s.variance;
    entries.data[slot].vbbr = s.vbbr;
    entries.data[slot].inconsistency = s.inconsistency;
    entries.data[slot].count = s.count;
    entries.data[slot].ray_dir = s.ray_dir;
    entries.data[slot].ray_t = s.ray_t;
    entries.data[slot].ray_luma = s.ray_luma;
    entries.data[slot].last_updated = pc.frame;
    entries.data[slot].phase = s.phase + 1u;
    entries.data[slot].guide = s.guide;
}
