#ifndef SURFEL_RAY_GLSL
#define SURFEL_RAY_GLSL

uvec2 g_size;
uint g_tiles_x;
uint g_tiles_y;

const float PI = 3.14159265359;
const uint HIT_GATHER_MAX = 16u;
const int GRID_LEVEL_PROBES = 5;
const float GRID_PLANE_MIN = 0.05;
const float GRID_PLANE_RADIUS = 0.25;
const vec2 R2 = vec2(0.7548776662, 0.5698402910);
const float RAY_FAR = 256.0;
const float RAY_OFFSET_MIN = 0.05;
const float RAY_OFFSET_RADIUS = 0.25;
const float RADIANCE_MAX = 16.0;
const float BOUNCE_ALBEDO_MAX = 0.9;
const float VISIBLE_TOLERANCE = 0.1;
const float VISIBLE_TOLERANCE_SLOPE = 0.01;
const float CASCADE_EDGE = 0.99;
const float CASCADE_WIDE_BIAS = 1.5;

bool finite(vec4 p_v) {
    return !any(isnan(p_v)) && !any(isinf(p_v));
}

vec3 cosine_dir(vec3 p_n, float p_u, float p_v) {
    const float r = sqrt(p_u);
    const float phi = 2.0 * PI * p_v;
    const vec3 up = abs(p_n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    const vec3 t = normalize(cross(up, p_n));
    const vec3 b = cross(p_n, t);
    return normalize(t * (r * cos(phi)) + b * (r * sin(phi)) + p_n * sqrt(max(1.0 - p_u, 0.0)));
}

vec3 cached_irradiance(vec3 p_position, vec3 p_normal) {
    const float expected = surfel_radius(p_position, p_normal, pc.camera.position.xyz, pc.camera.tan_half_fov_y);
    const int base_level = surfel_grid_level(surfel_grid_reach(expected));
    vec4 sum = vec4(0.0);
    for (int k = 0; k < GRID_LEVEL_PROBES; k++) {
        const int level = base_level + ((k & 1) != 0 ? (k + 1) / 2 : -(k / 2));
        if (level < 0 || level >= SURFEL_GRID_LEVELS) continue;
        const uint bucket = surfel_grid_bucket(ivec3(floor(p_position / surfel_grid_cell(level))), level);
        const uint count = min(pc.tiles.data[SURFEL_GRID_BASE + bucket], HIT_GATHER_MAX);
        const uint start = pc.tiles.data[SURFEL_GRID_CURSORS + bucket] - pc.tiles.data[SURFEL_GRID_BASE + bucket];
        for (uint i = 0u; i < count; i++) {
            const uint slot = start + i;
            if (slot >= SURFEL_GRID_SLOTS) break;
            const uint index = pc.tiles.data[SURFEL_GRID_SLOT_BASE + slot];
            const Surfel s = pc.surfels.data[index];
            if (s.normal_valid.w == 0.0) continue;
            const vec4 e = pc.irradiance.data[index];
            if (e.w <= 0.0) continue;
            if (abs(dot(p_position - s.position_radius.xyz, s.normal_valid.xyz)) > max(GRID_PLANE_MIN, s.position_radius.w * GRID_PLANE_RADIUS)) continue;
            const float w = surfel_coverage(vec4(s.position_radius.xyz, surfel_grid_reach(s.position_radius.w)), s.normal_valid.xyz, p_position, p_normal);
            if (w > 0.0) sum += vec4(e.rgb * w, w);
        }
        if (sum.w >= SURFEL_FULL_WEIGHT) break;
    }
    return sum.w > 0.0 ? sum.rgb / sum.w : vec3(0.0);
}

bool hit_visible(vec3 p_position) {
    const vec4 clip = pc.camera.curr_view_proj * vec4(p_position, 1.0);
    if (clip.w <= 0.0) return false;
    const vec2 uv = clip.xy / clip.w * 0.5 + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThanEqual(uv, vec2(1.0)))) return false;
    const uvec2 p = min(uvec2(uv * vec2(g_size)), g_size - 1u);
    const float depth = texelFetch(u_textures[pc.depth_index], ivec2(p), 0).r;
    if (depth == 0.0) return false;
    const float d = distance(p_position, pc.camera.position.xyz);
    return distance(surfel_pixel_position(pc.camera.inv_view_proj, p, g_size, depth), p_position) < VISIBLE_TOLERANCE + d * VISIBLE_TOLERANCE_SLOPE;
}

bool cascade_lit(vec3 p_position, vec3 p_normal, out float r_lit) {
    r_lit = 1.0;
    for (uint c = 0u; c < 3u; c++) {
        const uint index = pc.cascade_index[c];
        const vec4 params = pc.direct_light.cascade_params[c];
        if (index == 0xFFFFFFFFu || params.z == 0.0) continue;
        const vec3 s = (pc.direct_light.cascade_view_proj[c] * vec4(p_position + p_normal * params.x, 1.0)).xyz;
        if (max(abs(s.x), abs(s.y)) >= CASCADE_EDGE || s.z >= 1.0) continue;
        const float bias = c == 0u ? params.y : params.y * CASCADE_WIDE_BIAS;
        r_lit = texture(sampler2DShadow(u_textures[nonuniformEXT(index)], u_shadow_samplers[pc.shadow_sampler_index]), vec3(s.xy * 0.5 + 0.5, max(s.z, 0.0) - bias));
        return true;
    }
    return false;
}

float sun_visibility(Vertex p_x, vec3 p_l) {
    float lit;
    if (hit_visible(p_x.position) && cascade_lit(p_x.position, p_x.normal, lit)) return lit;
    return trace_occluded(p_x.position + p_x.normal * p_x.offset, p_l, RAY_FAR) ? 0.0 : 1.0;
}

vec3 hit_radiance(Vertex p_x) {
    const vec3 diffuse = p_x.base * (1.0 - p_x.metallic);
    vec3 radiance = p_x.emissive + min(diffuse, vec3(BOUNCE_ALBEDO_MAX)) * cached_irradiance(p_x.position, p_x.normal);
    const vec3 l = -pc.direct_light.direction;
    const float n_dot_l = dot(p_x.normal, l);
    if (n_dot_l > 0.0) radiance += diffuse / PI * pc.direct_light.illuminance * n_dot_l * sun_visibility(p_x, l);
    return radiance;
}

#endif
