#include <core/scene/component_serialize.h>
#include <string>
#include <algorithm>

namespace lumen {

void serialize(Archive& a, NameComponent& r_c)
{
    a.field("name", r_c.name);
}

void serialize(Archive& a, TransformComponent& r_c)
{
    a.field("position", r_c.position);
    a.field("rotation", r_c.rotation);
    a.field("scale", r_c.scale);
}

void serialize(Archive& a, MeshComponent& r_c)
{
    a.field("mesh", r_c.mesh);
    a.field("tint", r_c.tint);
}

void serialize(Archive& a, MovementComponent& r_c)
{
    a.field("player", r_c.player);
    a.field("wander", r_c.wander);
    a.field("strafe", r_c.strafe);
    a.field("radius", r_c.radius);
    a.field("height", r_c.height);
    a.field("step_up", r_c.step_up);
    a.field("max_slope", r_c.max_slope);
    a.field("walk_speed", r_c.walk_speed);
    a.field("run_speed", r_c.run_speed);
    a.field("sprint_speed", r_c.sprint_speed);
    a.field("crouch_speed", r_c.crouch_speed);
    a.field("crouch_height", r_c.crouch_height);
    a.field("acceleration", r_c.acceleration);
    a.field("deceleration", r_c.deceleration);
    a.field("turn_rate", r_c.turn_rate);
    a.field("brake", r_c.brake);
    a.field("redirect_rate", r_c.redirect_rate);
    a.field("responsiveness", r_c.responsiveness);
    a.field("jump_height", r_c.jump_height);
    a.field("air_control", r_c.air_control);
    a.field("mass", r_c.mass);
    if (!a.loading) return;
    r_c.mass = std::max(r_c.mass, 1.0f);
    r_c.radius = std::max(r_c.radius, 0.05f);
    r_c.height = std::max(r_c.height, r_c.radius * 2.0f + 0.01f);
    r_c.step_up = std::max(r_c.step_up, 0.0f);
    r_c.max_slope = std::clamp(r_c.max_slope, 0.0f, 89.0f);
}

void serialize(Archive& a, CameraComponent& r_c)
{
    uint32_t type = (uint32_t)r_c.type;
    a.field("type", type);
    a.field("distance", r_c.distance);
    a.field("shoulder", r_c.shoulder);
    a.field("pivot_height", r_c.pivot_height);
    a.field("radius", r_c.radius);
    a.field("pitch_min", r_c.pitch_min);
    a.field("pitch_max", r_c.pitch_max);
    a.field("head_bone", r_c.head_bone);
    a.field("eye_offset", r_c.eye_offset);
    a.field("fp_pitch_min", r_c.fp_pitch_min);
    a.field("fp_pitch_max", r_c.fp_pitch_max);
    a.field("hide_head", r_c.hide_head);
    a.field("actions_third_person", r_c.actions_third_person);
    if (!a.loading) return;
    r_c.type = type < (uint32_t)CameraType::COUNT ? (CameraType)type : CameraType::ORBIT;
}

void serialize(Archive& a, CharacterComponent& r_c)
{
    a.field("set", r_c.set);
}

void serialize(Archive& a, LookAtComponent& r_c)
{
    a.field("yaw_max", r_c.yaw_max);
    a.field("pitch_max", r_c.pitch_max);
    a.field("speed", r_c.speed);
    a.field("turn_speed", r_c.turn_speed);
    a.field("camera_weight", r_c.camera_weight);
    a.field("split", r_c.split);
    if (!a.loading) return;
    r_c.yaw_max = std::clamp(r_c.yaw_max, 0.0f, 180.0f);
    r_c.pitch_max = std::clamp(r_c.pitch_max, 0.0f, 89.0f);
    r_c.speed = std::max(r_c.speed, 0.1f);
    r_c.turn_speed = std::clamp(r_c.turn_speed, 10.0f, 1000.0f);
    r_c.camera_weight = std::clamp(r_c.camera_weight, 0.0f, 1.0f);
    r_c.split = max(r_c.split, vec3(0.0f));
}

void serialize(Archive& a, AttentionPointComponent& r_c)
{
    a.field("enabled", r_c.enabled);
    a.field("priority", r_c.priority);
    a.field("radius", r_c.radius);
    a.field("head", r_c.head);
    a.field("offset", r_c.offset);
    if (!a.loading) return;
    r_c.priority = std::clamp(r_c.priority, 0.0f, 1.0f);
    r_c.radius = std::max(r_c.radius, 0.0f);
}

void serialize(Archive& a, WaterSourceComponent& r_c)
{
    uint32_t type = (uint32_t)r_c.type;
    a.field("type", type);
    a.field("half_extents", r_c.half_extents);
    a.field("flow", r_c.flow);
    if (!a.loading) return;
    r_c.type = type < (uint32_t)WaterSourceType::COUNT ? (WaterSourceType)type : WaterSourceType::SPRING;
    r_c.half_extents = max(r_c.half_extents, vec3(0.01f));
    r_c.flow = std::max(r_c.flow, 0.0f);
}

void serialize(Archive& a, CollisionComponent& r_c)
{
    uint32_t source = (uint32_t)r_c.source;
    a.field("source", source);
    uint32_t motion = (uint32_t)r_c.motion;
    a.field("motion", motion);
    r_c.motion = motion <= (uint32_t)PhysicsMotion::DYNAMIC ? (PhysicsMotion)motion : PhysicsMotion::STATIC;
    a.field("mass", r_c.mass);
    a.field("friction", r_c.friction);
    a.field("restitution", r_c.restitution);
    a.field("trigger", r_c.trigger);
    uint32_t count = r_c.shape_count;
    a.field("shape_count", count);
    count = std::min(count, COLLISION_MAX_SHAPES);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < count; i++) {
        const std::string p = "shape" + std::to_string(i) + "_";
        CollisionShapeEntry s = r_c.shapes[i];
        uint32_t type = (uint32_t)s.type;
        a.field((p + "type").c_str(), type);
        a.field((p + "position").c_str(), s.position);
        a.field((p + "rotation").c_str(), s.rotation);
        a.field((p + "half_extents").c_str(), s.half_extents);
        a.field((p + "radius").c_str(), s.radius);
        a.field((p + "half_height").c_str(), s.half_height);
        a.field((p + "top_radius").c_str(), s.top_radius);
        if (!a.loading) continue;
        s.type = type < (uint32_t)CollisionShapeType::COUNT ? (CollisionShapeType)type : CollisionShapeType::BOX;
        r_c.shapes[kept++] = s;
    }
    if (!a.loading) return;
    r_c.shape_count = kept;
    r_c.source = source < (uint32_t)CollisionSource::COUNT ? (CollisionSource)source : CollisionSource::MESH;
}

void serialize(Archive& a, ParentComponent& r_c)
{
    a.field("parent", r_c.parent);
}

void serialize(Archive& a, TemplateInstanceComponent& r_c)
{
    a.field("template", r_c.tmpl);
}

void serialize(Archive& a, EnvironmentSettings& r_c)
{
    a.field("plain_materials", r_c.plain_materials);
    a.field("reflections", r_c.reflections);
    a.field("time_of_day", r_c.time_of_day);
    a.field("latitude", r_c.latitude);
    a.field("sun_heading", r_c.sun_heading);
    a.field("sun_intensity", r_c.sun_intensity);
    a.field("haze", r_c.haze);
    a.field("moon_phase", r_c.moon_phase);
    a.field("day_cycle_speed", r_c.day_cycle_speed);
    a.field("exposure_compensation", r_c.exposure_compensation);
    a.field("exposure_adapt_range", r_c.exposure_adapt_range);
    a.field("night_exposure", r_c.night_exposure);
    a.field("exposure_speed", r_c.exposure_speed);
    a.field("fog", r_c.fog);
    a.field("fog_density", r_c.fog_density);
    a.field("fog_height", r_c.fog_height);
    a.field("fog_falloff", r_c.fog_falloff);
    a.field("fog_anisotropy", r_c.fog_anisotropy);
    a.field("fog_noise", r_c.fog_noise);
    a.field("clouds", r_c.clouds);
    a.field("cloud_coverage", r_c.cloud_coverage);
    a.field("cloud_density", r_c.cloud_density);
    a.field("cloud_bottom", r_c.cloud_bottom);
    a.field("cloud_thickness", r_c.cloud_thickness);
    a.field("wind_speed", r_c.wind_speed);
    a.field("wind_heading", r_c.wind_heading);
}

void serialize(Archive& a, ShadowSettings& r_c)
{
    a.field("near_field", r_c.near_field);
    a.field("dynamic_cascades", r_c.dynamic_cascades);
    a.field("static_cascades", r_c.static_cascades);
    a.field("terrain_cascade", r_c.terrain_cascade);
    a.field("contact_shadows", r_c.contact_shadows);
}

void serialize(Archive& a, PhysicsSettings& r_c)
{
    a.field("gravity", r_c.gravity);
}

void serialize(Archive& a, TerrainSettings& r_c)
{
    a.field("terrain", r_c.terrain);
}

void serialize(Archive& a, WaterSettings& r_c)
{
    a.field("simulate", r_c.simulate);
    a.field("render", r_c.render);
    a.field("bake", r_c.bake);
    a.field("bake_time", r_c.bake_time);
    a.field("cell_size", r_c.cell_size);
    a.field("substeps", r_c.substeps);
    a.field("sim_radius", r_c.sim_radius);
    a.field("vorticity", r_c.vorticity);
    a.field("cfl_limit", r_c.cfl_limit);
    a.field("flux_depth_cap", r_c.flux_depth_cap);
    a.field("foam_decay", r_c.foam_decay);
    a.field("foam_gain", r_c.foam_gain);
    a.field("bed_probe", r_c.bed_probe);
    a.field("caustics", r_c.caustics);
    a.field("push_water", r_c.push_water);
    if (!a.loading) return;
    r_c.cell_size = std::clamp(r_c.cell_size, 0.1f, 2.0f);
    r_c.substeps = std::clamp(r_c.substeps, 1u, 8u);
    r_c.sim_radius = std::clamp(r_c.sim_radius, 8.0f, 512.0f);
    r_c.bake_time = std::clamp(r_c.bake_time, 5.0f, 3600.0f);
    r_c.cfl_limit = std::clamp(r_c.cfl_limit, 0.01f, 0.9f);
}

}
