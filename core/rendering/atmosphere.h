#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace lumen {

using namespace glm;

struct Atmosphere
{
    static constexpr float BOTTOM = 6360.0f;
    static constexpr float TOP = 6460.0f;
    static constexpr vec3 RAYLEIGH = vec3(5.802e-3f, 13.558e-3f, 33.1e-3f);
    static constexpr float RAYLEIGH_HEIGHT = 8.0f;
    static constexpr float MIE_EXTINCTION = 4.44e-3f;
    static constexpr float MIE_HEIGHT = 1.2f;
    static constexpr vec3 OZONE = vec3(0.650e-3f, 1.881e-3f, 0.085e-3f);
    static constexpr float OZONE_CENTER = 25.0f;
    static constexpr float OZONE_WIDTH = 15.0f;
    static constexpr float MIN_ALTITUDE = 0.0002f;
    static constexpr float MAX_ALTITUDE = 90.0f;
    static constexpr uint32_t SUN_STEPS = 40;

    static float camera_radius(float p_world_y)
    {
        return BOTTOM + std::clamp(p_world_y * 0.001f, MIN_ALTITUDE, MAX_ALTITUDE);
    }

    static vec3 extinction(float p_radius, float p_haze)
    {
        const float h = std::max(p_radius - BOTTOM, 0.0f);
        const float ozone = std::max(0.0f, 1.0f - std::abs(h - OZONE_CENTER) / OZONE_WIDTH);
        return RAYLEIGH * std::exp(-h / RAYLEIGH_HEIGHT) + vec3(MIE_EXTINCTION * std::exp(-h / MIE_HEIGHT) * p_haze) + OZONE * ozone;
    }

    static vec3 sun_transmittance(float p_radius, vec3 p_to_sun, float p_haze)
    {
        const vec3 o = vec3(0.0f, p_radius, 0.0f);
        const vec3 d = normalize(p_to_sun);
        const float b = dot(o, d);
        const float ground = b * b - (dot(o, o) - BOTTOM * BOTTOM);
        if (ground >= 0.0f && -b - std::sqrt(ground) >= 0.0f) return vec3(0.0f);
        const float top = b * b - (dot(o, o) - TOP * TOP);
        if (top < 0.0f) return vec3(1.0f);
        const float t_max = -b + std::sqrt(top);
        if (t_max <= 0.0f) return vec3(1.0f);
        const float dt = t_max / (float)SUN_STEPS;
        vec3 depth = vec3(0.0f);
        for (uint32_t i = 0; i < SUN_STEPS; i++) depth += extinction(length(o + d * ((float)i + 0.5f) * dt), p_haze) * dt;
        return exp(-depth);
    }
};

}
