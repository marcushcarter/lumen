#ifndef SURFEL_UPSAMPLE_GLSL
#define SURFEL_UPSAMPLE_GLSL

bool surfel_upsample(uint p_gi_index, ivec2 p_pixel, float p_distance, out vec3 r_irradiance) {
    r_irradiance = vec3(0.0);
    const ivec2 half_size = textureSize(u_textures[nonuniformEXT(p_gi_index)], 0);
    const vec2 f = vec2(p_pixel) * 0.5;
    const ivec2 base = ivec2(floor(f));
    const vec2 t = f - vec2(base);
    const float tolerance = p_distance * 0.02 + 0.05;
    vec4 sum = vec4(0.0);
    vec3 nearest = vec3(0.0);
    float nearest_gap = 1e30;
    for (int k = 0; k < 4; k++) {
        const ivec2 o = ivec2(k & 1, k >> 1);
        const vec4 v = texelFetch(u_textures[nonuniformEXT(p_gi_index)], clamp(base + o, ivec2(0), half_size - 1), 0);
        if (v.a <= 0.0) continue;
        const float gap = abs(v.a - p_distance);
        if (gap < nearest_gap) {
            nearest_gap = gap;
            nearest = v.rgb;
        }
        const vec2 b = mix(1.0 - t, t, vec2(o));
        const float w = b.x * b.y * exp(-gap / tolerance);
        sum += vec4(v.rgb * w, w);
    }
    if (sum.w > 1e-4) {
        r_irradiance = sum.rgb / sum.w;
        return true;
    }
    r_irradiance = nearest;
    return nearest_gap < 1e30;
}

#endif
