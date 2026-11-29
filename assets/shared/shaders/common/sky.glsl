#ifndef SKY_GLSL
#define SKY_GLSL

const vec3 SKY_ZENITH = vec3(0.22, 0.42, 0.78);
const vec3 SKY_HORIZON = vec3(0.78, 0.84, 0.90);
const vec3 SKY_GROUND = vec3(0.45, 0.47, 0.48);
const vec3 SUN_COLOR = vec3(3.2, 2.95, 2.6);
const float SKY_GRADIENT = 0.55;
const float SKY_GROUND_FADE = 4.0;
const float SKY_SCALE = 1.15;
const float SUN_GLOW_WIDE = 0.06;
const float SUN_GLOW_TIGHT = 0.25;
const float SUN_DISC = 8.0;
const vec3 AMBIENT_DOWN = vec3(0.30, 0.28, 0.25);
const vec3 AMBIENT_UP = vec3(0.42, 0.55, 0.72);
const float AMBIENT_STRENGTH = 0.55;

vec3 sky_radiance(vec3 p_dir, vec3 p_to_sun, float p_angular_radius, bool p_disc) {
    const float y = p_dir.y;
    vec3 c = y >= 0.0 ? mix(SKY_HORIZON, SKY_ZENITH, pow(y, SKY_GRADIENT)) : mix(SKY_HORIZON, SKY_GROUND, pow(min(-y * SKY_GROUND_FADE, 1.0), 0.5));
    const float s = max(dot(p_dir, p_to_sun), 0.0);
    const float s2 = s * s;
    const float s6 = s2 * s2 * s2;
    float s64 = s2 * s2;
    s64 *= s64;
    s64 *= s64;
    s64 *= s64;
    s64 *= s64;
    c += SUN_COLOR * (SUN_GLOW_WIDE * s6 + SUN_GLOW_TIGHT * s64);
    c *= SKY_SCALE;
    if (p_disc && s >= cos(p_angular_radius)) c += SUN_COLOR * SUN_DISC;
    return c;
}

vec3 sky_ambient(vec3 p_n) {
    return mix(AMBIENT_DOWN, AMBIENT_UP, p_n.y * 0.5 + 0.5) * AMBIENT_STRENGTH;
}

#endif
