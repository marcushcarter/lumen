#ifndef SURFEL_GI_GUIDE_GLSL
#define SURFEL_GI_GUIDE_GLSL

const float SURFEL_GI_GUIDE_LEVELS = 1023.0;
const float SURFEL_GI_GUIDE_STRIDE = 1024.0;

float surfel_gi_guide_pack(vec2 p_encoded) {
    const vec2 q = round(clamp(p_encoded, 0.0, 1.0) * SURFEL_GI_GUIDE_LEVELS);
    return 1.0 + q.x * SURFEL_GI_GUIDE_STRIDE + q.y;
}

vec3 surfel_gi_guide_normal(float p_w) {
    const float v = p_w - 1.0;
    const float qx = floor(v / SURFEL_GI_GUIDE_STRIDE);
    return gbuffer_decode_normal(vec2(qx, v - qx * SURFEL_GI_GUIDE_STRIDE) / SURFEL_GI_GUIDE_LEVELS);
}

#endif
