#ifndef SSGI_COMMON_GLSL
#define SSGI_COMMON_GLSL

const float SSGI_SKY_FRACTION = 0.999;
const float SSGI_MAX_HISTORY = 8.0;
const vec3 SSGI_LUMA = vec3(0.2126, 0.7152, 0.0722);

struct SsgiRays {
    vec3 center;
    vec3 dx;
    vec3 dy;
};

float ssgi_linear_depth(float p_raw, float p_near, float p_far) {
    return p_near * p_far / (p_raw * (p_far - p_near) + p_near);
}

vec3 ssgi_near_point(CameraBuffer p_camera, vec2 p_ndc) {
    const vec4 h = p_camera.inv_view_proj * vec4(p_ndc, 1.0, 1.0);
    return h.xyz / h.w - p_camera.position.xyz;
}

SsgiRays ssgi_rays(CameraBuffer p_camera, vec2 p_ndc) {
    SsgiRays r;
    r.center = ssgi_near_point(p_camera, p_ndc);
    r.dx = ssgi_near_point(p_camera, p_ndc + vec2(1.0, 0.0)) - r.center;
    r.dy = ssgi_near_point(p_camera, p_ndc + vec2(0.0, 1.0)) - r.center;
    return r;
}

vec3 ssgi_ray(SsgiRays p_rays, vec2 p_origin, vec2 p_ndc) {
    const vec2 o = p_ndc - p_origin;
    return p_rays.center + p_rays.dx * o.x + p_rays.dy * o.y;
}

#endif
