#pragma once
#include <glm/glm.hpp>
#include <core/assets/guid.h>
#include <cstdint>
#include <algorithm>
#include <cmath>

namespace lumen {

using namespace glm;

struct EnvironmentSettings
{
    static constexpr float SUN_ANGULAR_RADIUS = 0.0046525f;
    static constexpr float MOON_ANGULAR_RADIUS = 0.0045f;
    static constexpr float MOON_FULL_RATIO = 2.5e-6f;
    static constexpr float MOON_PHASE_POWER = 3.0f;
    static constexpr float MOON_SWITCH_SIN = -0.05f;
    static constexpr float TWO_PI = 6.28318530718f;

    bool plain_materials = false;
    bool reflections = true;

    float time_of_day = 16.0f;
    float latitude = 35.0f;
    float sun_heading = 0.0f;
    float sun_intensity = 10.0f;
    float haze = 1.0f;
    float moon_phase = 0.5f;
    float day_cycle_speed = 0.1f;

    float exposure_compensation = 0.0f;
    float exposure_adapt_range = 1.0f;
    float night_exposure = -1.0f;
    float exposure_speed = 1.5f;

    bool fog = true;
    float fog_density = 0.0005f;
    float fog_height = 0.0f;
    float fog_falloff = 0.02f;
    float fog_anisotropy = 0.6f;
    float fog_noise = 0.5f;

    bool clouds = true;
    float cloud_coverage = 0.45f;
    float cloud_density = 1.0f;
    float cloud_bottom = 1500.0f;
    float cloud_thickness = 2000.0f;
    float wind_speed = 10.0f;
    float wind_heading = 30.0f;

    vec3 _body_direction(float p_hour_angle) const
    {
        const float lat = radians(latitude);
        const vec3 s = vec3(-sin(p_hour_angle), cos(p_hour_angle) * cos(lat), cos(p_hour_angle) * sin(lat));
        const float a = radians(sun_heading);
        const vec3 r = vec3(s.x * cos(a) + s.z * sin(a), s.y, -s.x * sin(a) + s.z * cos(a));
        return -normalize(r);
    }

    float _hour_angle() const { return (time_of_day - 12.0f) / 24.0f * TWO_PI; }

    mat3 star_frame() const
    {
        const float lat = radians(latitude);
        const float a = radians(sun_heading);
        const vec3 east = vec3(-cos(a), 0.0f, sin(a));
        const vec3 up = vec3(sin(a) * sin(lat), cos(lat), cos(a) * sin(lat));
        const vec3 pole = normalize(cross(east, up));
        const float h = _hour_angle();
        const vec3 x = up * cos(h) + east * sin(h);
        const vec3 y = cross(pole, x);
        return transpose(mat3(x, y, pole));
    }

    vec3 sun_direction() const { return _body_direction(_hour_angle()); }
    vec3 moon_direction() const { return _body_direction(_hour_angle() - moon_phase * TWO_PI); }

    float moon_illumination() const
    {
        const float lit = 0.5f * (1.0f - dot(sun_direction(), moon_direction()));
        return MOON_FULL_RATIO * std::pow(std::clamp(lit, 0.0f, 1.0f), MOON_PHASE_POWER);
    }

    bool moon_casts() const { return -sun_direction().y < MOON_SWITCH_SIN; }
    vec3 light_direction() const { return moon_casts() ? moon_direction() : sun_direction(); }

    bool operator==(const EnvironmentSettings&) const = default;
};

struct ShadowSettings
{
    bool near_field = true;
    bool dynamic_cascades = true;
    bool static_cascades = true;
    bool terrain_cascade = true;
    bool contact_shadows = true;

    bool operator==(const ShadowSettings&) const = default;
};

struct PhysicsSettings
{
    float gravity = 9.81f;

    bool operator==(const PhysicsSettings&) const = default;
};

struct TerrainSettings
{
    Guid terrain;

    bool operator==(const TerrainSettings&) const = default;
};

struct WaterSettings
{
    bool simulate = true;
    bool render = true;
    Guid bake;
    float bake_time = 120.0f;
    float cell_size = 0.25f;
    uint32_t substeps = 2;
    float sim_radius = 48.0f;
    float vorticity = 1.6f;
    float cfl_limit = 0.45f;
    float flux_depth_cap = 1.0f;
    float foam_decay = 0.9f;
    float foam_gain = 2.0f;
    float bed_probe = 10.0f;
    bool caustics = true;
    bool push_water = true;

    bool active() const { return simulate || render; }

    bool operator==(const WaterSettings&) const = default;
};

}
