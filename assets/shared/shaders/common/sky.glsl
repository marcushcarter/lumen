#ifndef SKY_GLSL
#define SKY_GLSL

const vec3 SKY_ZENITH = vec3(0.25, 0.45, 0.85);
const vec3 SKY_HORIZON = vec3(0.7, 0.8, 0.95);
const vec3 SKY_GROUND = vec3(0.12);
const float SKY_LIGHT_STRENGTH = 0.35;
const float SKY_PI = 3.14159265359;
const vec3 AMBIENT_DOWN = vec3(0.30, 0.28, 0.25);
const vec3 AMBIENT_UP = vec3(0.42, 0.55, 0.72);
const float AMBIENT_STRENGTH = 0.55;

float sky_sun_scale(vec3 p_illuminance) {
    return max(max(p_illuminance.r, max(p_illuminance.g, p_illuminance.b)), 1e-6) / SKY_PI;
}

vec3 sky_color(vec3 p_dir) {
    if (p_dir.y < 0.0) return SKY_GROUND;
    return mix(SKY_HORIZON, SKY_ZENITH, sqrt(clamp(p_dir.y, 0.0, 1.0)));
}

vec3 sky_radiance(vec3 p_dir, vec3 p_illuminance, bool p_background) {
    return sky_color(p_dir) * (p_background ? 1.0 : SKY_LIGHT_STRENGTH) * sky_sun_scale(p_illuminance);
}

vec3 sky_ambient(vec3 p_n) {
    return mix(AMBIENT_DOWN, AMBIENT_UP, p_n.y * 0.5 + 0.5) * AMBIENT_STRENGTH;
}

#endif
