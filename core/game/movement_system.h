#pragma once
#include <core/game/game_session.h>
#include <core/physics/physics_types.h>
#include <core/scene/components.h>
#include <core/scene/scene.h>
#include <unordered_map>

namespace lumen {

struct PhysicsSystem;
struct PhysicsWorld;

struct MovementSystem : GameSystem
{
    MovementSystem() { name = "Movement"; }

    static constexpr float WALK_INPUT = 0.5f;
    static constexpr float GROUND_PROBE = 50.0f;
    static constexpr float PIVOT_ANGLE = 120.0f;
    static constexpr float PIVOT_HYSTERESIS = 20.0f;
    static constexpr float PIVOT_SPEED = 0.6f;
    static constexpr float AIR_GRIP = 0.3f;
    static constexpr float JUMP_BUFFER = 0.15f;
    static constexpr float COYOTE_TIME = 0.12f;
    static constexpr float JUMP_LOCK = 0.15f;
    static constexpr float MANTLE_MIN = 0.5f;
    static constexpr float MANTLE_AIR_MIN = 0.2f;
    static constexpr float MANTLE_MAX = 2.3f;
    static constexpr float MANTLE_REACH = 0.5f;
    static constexpr float MANTLE_INSET = 0.1f;
    static constexpr float MANTLE_HAND_SPREAD = 0.25f;
    static constexpr float MANTLE_EDGE_TOLERANCE = 0.15f;
    static constexpr float MANTLE_SLIDE_MAX = 0.4f;
    static constexpr float MANTLE_AUTO_MAX = 1.2f;
    static constexpr float MANTLE_AUTO_SPEED = 1.0f;
    static constexpr float MANTLE_AUTO_ALIGN = 0.8f;
    static constexpr float MANTLE_SLIDE_STEP = 0.05f;
    static constexpr float MANTLE_ROOM_CLEARANCE = 0.05f;
    static constexpr uint32_t MANTLE_SURFACES = physics_layer_bit(PhysicsLayer::STATIC) | physics_layer_bit(PhysicsLayer::KINEMATIC);
    static constexpr float MANTLE_PROBE_LOW = 0.45f;
    static constexpr float MANTLE_AIR_RISE = 2.0f;
    static constexpr float MANTLE_AIR_DELAY = 0.1f;
    static constexpr float WANDER_RADIUS = 8.0f;
    static constexpr float WANDER_ARRIVE = 0.5f;
    static constexpr float WANDER_WAIT_MIN = 2.0f;
    static constexpr float WANDER_WAIT_MAX = 6.0f;
    static constexpr float WANDER_STUCK_SPEED = 0.3f;
    static constexpr float WANDER_STUCK_TIME = 1.5f;
    static constexpr float WANDER_WALL_LOOK = 0.35f;
    static constexpr float LAND_PROBE = 4.0f;
    static constexpr float LAND_PROBE_UP = 0.2f;
    static constexpr float CONTACT_CELL = 1.0f;
    static constexpr float CONTACT_SEPARATE = 8.0f;
    static constexpr float CONTACT_FIRMNESS = 0.8f;
    static constexpr float CONTACT_YIELD = 1.5f;
    static constexpr float CONTACT_BRUSH_LEAN = 1.5f;
    static constexpr float CONTACT_HIT_LEAN = 0.5f;
    static constexpr float CONTACT_BARGE_LEAN = 0.35f;
    static constexpr float CONTACT_LEAN_MAX = 1.5f;
    static constexpr float CONTACT_LEAN_ATTACK = 20.0f;
    static constexpr float CONTACT_LEAN_DECAY = 3.0f;
    static constexpr float REACT_BUMP = 0.6f;
    static constexpr float REACT_SHOVE = 2.0f;
    static constexpr float REACT_BUMP_TIME = 0.5f;
    static constexpr float REACT_SHOVE_TIME = 1.0f;
    static constexpr float REACT_PLAYER_TIME = 0.4f;
    static constexpr float REACT_REFRESH = 0.15f;
    static constexpr float REACT_STEP_GAIN = 1.2f;
    static constexpr float REACT_STEP_MAX = 3.5f;

    struct Ledge {
        vec3 target = vec3(0.0f);
        float facing = 0.0f;
        float height = 0.0f;
    };

    struct Body {
        Entity entity = ENTITY_NULL;
        PhysicsCharacterId id;
        float radius = 0.0f;
        float height = 0.0f;
        float max_slope = 0.0f;
        vec3 separate = vec3(0.0f);
        bool landed = false;
        bool seen = false;
    };

    struct Agent {
        Body* body = nullptr;
        MovementComponent* move = nullptr;
        vec3 position = vec3(0.0f);
        float inv_mass = 0.0f;
        vec3 lean = vec3(0.0f);
    };

    PhysicsSystem* physics = nullptr;
    std::unordered_map<uint64_t, Body> bodies;
    std::vector<Agent> _agents;
    std::vector<std::pair<uint64_t, uint32_t>> _cells;

    void start(GameSession& r_session) override;
    void update(GameSession& r_session, float p_dt) override;
    void stop(GameSession& r_session) override;

    void _player_input(const GameSession& p_session, const Scene& p_world, Entity p_entity, MovementComponent& r_move) const;
    void _wander(const PhysicsWorld& p_world, Entity p_entity, const vec3& p_position, MovementComponent& r_move, float p_dt) const;
    void _contacts(Scene& r_world, float p_dt);
    void _hit(Agent& r_agent, const vec3& p_push, const vec3& p_pusher_velocity, const vec3& p_from, float p_severity) const;
    void _stagger(const vec3& p_position, MovementComponent& r_move, float p_dt) const;
    void _clear();
    bool _ledge(const PhysicsWorld& p_world, const vec3& p_feet, const vec3& p_dir, const MovementComponent& p_move, float p_min, float p_max, Ledge& r_ledge) const;
};

}
