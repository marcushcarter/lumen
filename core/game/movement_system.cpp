#include <core/game/movement_system.h>
#include <core/game/physics_system.h>
#include <core/scene/components.h>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>

namespace lumen {

static const vec3 MOVE_UP(0.0f, 1.0f, 0.0f);
static constexpr float TELEPORT_DISTANCE = 0.5f;

static vec3 _flat(const vec3& p_v)
{
    const vec3 v(p_v.x, 0.0f, p_v.z);
    const float len = length(v);
    return len > 1e-5f ? v / len : vec3(0.0f);
}

static float _wrap_angle(float p_radians)
{
    p_radians = std::fmod(p_radians + glm::pi<float>(), glm::two_pi<float>());
    if (p_radians < 0.0f) p_radians += glm::two_pi<float>();
    return p_radians - glm::pi<float>();
}

void MovementSystem::start(GameSession& r_session)
{
    (void)r_session;
    _clear();
}

void MovementSystem::stop(GameSession& r_session)
{
    (void)r_session;
    _clear();
}

void MovementSystem::_clear()
{
    if (physics && physics->physics.initialized()) {
        for (auto& [k, body] : bodies) physics->physics.destroy_character(body.id);
    }
    bodies.clear();
}

bool MovementSystem::_ledge(const PhysicsWorld& p_world, const vec3& p_feet, const vec3& p_dir, const MovementComponent& p_move, float p_min, float p_max, Ledge& r_ledge) const
{
    const float reach = p_move.radius + MANTLE_REACH;
    const float probes[3] = { MANTLE_PROBE_LOW, p_move.height * 0.5f, p_move.height * 0.85f };
    PhysicsQuery surfaces;
    surfaces.layers = MANTLE_SURFACES;
    PhysicsHit wall;
    bool found = false;
    for (float h : probes) {
        PhysicsHit hit;
        if (!p_world.raycast(p_feet + MOVE_UP * h, p_dir, reach, hit, surfaces) || std::abs(hit.normal.y) > 0.5f) continue;
        if (found && hit.distance >= wall.distance) continue;
        wall = hit;
        found = true;
    }
    if (!found) return false;
    const vec3 normal = _flat(wall.normal);
    if (normal == vec3(0.0f)) return false;
    const vec3 over = wall.position - normal * (p_move.radius + MANTLE_INSET);
    const float top = p_feet.y + MANTLE_MAX + MANTLE_INSET;
    const float drop = top - (p_feet.y + p_min);
    const float walkable = std::cos(glm::radians(p_move.max_slope));
    const vec3 side = normalize(cross(MOVE_UP, normal));
    static thread_local std::vector<PhysicsBodyId> t_blocking;
    const float room = p_move.radius * 0.9f;
    auto fits = [&](const vec3& p_center, PhysicsHit& r_ledge) {
        if (!p_world.raycast(vec3(p_center.x, top, p_center.z), -MOVE_UP, drop, r_ledge, surfaces) || r_ledge.distance < 0.02f) return false;
        if (r_ledge.normal.y < walkable) return false;
        const float h = r_ledge.position.y - p_feet.y;
        if (h < p_min || h > p_max) return false;
        for (float s : { -MANTLE_HAND_SPREAD, MANTLE_HAND_SPREAD }) {
            const vec3 grip = p_center + side * s;
            PhysicsHit hand;
            if (!p_world.raycast(vec3(grip.x, top, grip.z), -MOVE_UP, drop, hand, surfaces) || hand.distance < 0.02f) return false;
            if (hand.normal.y < walkable || std::abs(hand.position.y - r_ledge.position.y) > MANTLE_EDGE_TOLERANCE) return false;
        }
        for (float y = room + MANTLE_ROOM_CLEARANCE; y <= p_move.height - room + 1e-3f; y += room) {
            if (p_world.overlap_sphere(r_ledge.position + MOVE_UP * y, room, t_blocking) > 0) return false;
        }
        return true;
    };
    PhysicsHit ledge;
    bool placed = fits(over, ledge);
    for (float shift = MANTLE_SLIDE_STEP; !placed && shift <= MANTLE_SLIDE_MAX + 1e-4f; shift += MANTLE_SLIDE_STEP) {
        placed = fits(over + side * shift, ledge) || fits(over - side * shift, ledge);
    }
    if (!placed) return false;
    const float height = ledge.position.y - p_feet.y;
    PhysicsHit roof;
    if (p_world.raycast(p_feet + MOVE_UP * p_move.height, MOVE_UP, std::max(height, 0.05f), roof)) return false;
    r_ledge.target = ledge.position;
    r_ledge.facing = std::atan2(-normal.x, -normal.z);
    r_ledge.height = height;
    return true;
}

void MovementSystem::_player_input(const GameSession& p_session, const Scene& p_world, Entity p_entity, MovementComponent& r_move) const
{
    (void)p_world;
    (void)p_entity;
    const vec3 look = p_session.camera.rotation * vec3(0.0f, 0.0f, -1.0f);
    vec3 forward = _flat(look);
    if (forward == vec3(0.0f)) forward = vec3(std::sin(r_move.facing), 0.0f, std::cos(r_move.facing));
    const vec3 right(-forward.z, 0.0f, forward.x);
    const vec2 input = p_session.input.move;
    vec3 want = right * input.x + forward * input.y;
    const float mag = length(want);
    if (mag > 1.0f) want /= mag;
    r_move.want_move = want;
    r_move.want_look = look;
    if (p_session.input.crouch_toggle) r_move.want_crouch = !r_move.want_crouch;
    if (p_session.input.roll && r_move.grounded && !r_move.rolling) r_move.want_roll = true;
    if (p_session.input.jump) r_move.jump_buffer = JUMP_BUFFER;
    if (p_session.input.sprint && mag > 0.01f) r_move.want_crouch = false;
    if (p_session.input.sprint) r_move.want_gait = MoveGait::SPRINT;
    else r_move.want_gait = std::min(mag, 1.0f) < WALK_INPUT ? MoveGait::WALK : MoveGait::RUN;
}

static float _random(uint32_t& r_seed)
{
    r_seed ^= r_seed << 13;
    r_seed ^= r_seed >> 17;
    r_seed ^= r_seed << 5;
    return (float)(r_seed & 0xFFFFFF) / (float)0x1000000;
}

void MovementSystem::_wander(const PhysicsWorld& p_world, Entity p_entity, const vec3& p_position, MovementComponent& r_move, float p_dt) const
{
    auto pick = [&] {
        const float angle = _random(r_move.wander_seed) * glm::two_pi<float>();
        const float dist = std::sqrt(_random(r_move.wander_seed)) * WANDER_RADIUS;
        r_move.wander_target = r_move.wander_home + vec3(std::sin(angle), 0.0f, std::cos(angle)) * dist;
        r_move.wander_stuck = 0.0f;
    };
    auto rest = [&] {
        r_move.wander_wait = WANDER_WAIT_MIN + _random(r_move.wander_seed) * (WANDER_WAIT_MAX - WANDER_WAIT_MIN);
    };
    if (!r_move.wander_ready) {
        r_move.wander_ready = true;
        r_move.wander_home = p_position;
        r_move.wander_seed = (p_entity.index * 2654435761u) ^ (p_entity.generation * 40503u) ^ 0x9E3779B9u;
        if (r_move.wander_seed == 0) r_move.wander_seed = 1;
        r_move.wander_target = p_position;
        r_move.wander_wait = _random(r_move.wander_seed) * WANDER_WAIT_MAX;
    }
    r_move.want_gait = MoveGait::WALK;
    r_move.want_move = vec3(0.0f);
    if (r_move.wander_wait > 0.0f) {
        r_move.wander_wait -= p_dt;
        if (r_move.wander_wait <= 0.0f) pick();
        return;
    }
    const vec3 to(r_move.wander_target.x - p_position.x, 0.0f, r_move.wander_target.z - p_position.z);
    const float dist = length(to);
    if (dist < WANDER_ARRIVE) {
        rest();
        return;
    }
    const float speed = length(vec2(r_move.velocity.x, r_move.velocity.z));
    r_move.wander_stuck = speed < WANDER_STUCK_SPEED ? r_move.wander_stuck + p_dt : 0.0f;
    if (r_move.wander_stuck > WANDER_STUCK_TIME) {
        rest();
        return;
    }
    const vec3 dir = to / dist;
    if (r_move.grounded && !r_move.mantling) {
        PhysicsQuery surfaces;
        surfaces.layers = MANTLE_SURFACES;
        bool wall = false;
        for (float h : { MANTLE_PROBE_LOW, r_move.height * 0.5f }) {
            PhysicsHit hit;
            if (p_world.raycast(p_position + MOVE_UP * h, dir, r_move.radius + WANDER_WALL_LOOK, hit, surfaces) && std::abs(hit.normal.y) < 0.5f) wall = true;
        }
        if (wall) {
            Ledge ledge;
            if (_ledge(p_world, p_position, dir, r_move, MANTLE_MIN, MANTLE_MAX, ledge)) {
                r_move.jump_buffer = JUMP_BUFFER;
            } else {
                rest();
                return;
            }
        }
    }
    r_move.want_move = dir;
    r_move.want_look = r_move.want_move;
}

void MovementSystem::_hit(Agent& r_agent, const vec3& p_push, const vec3& p_pusher_velocity, const vec3& p_from, float p_severity) const
{
    MovementComponent& m = *r_agent.move;
    r_agent.lean += p_push * (p_severity * CONTACT_HIT_LEAN);
    if (p_severity < REACT_BUMP) return;
    const MoveReact level = p_severity >= REACT_SHOVE ? MoveReact::SHOVE : MoveReact::BUMP;
    if ((m.player && level < MoveReact::SHOVE) || m.mantling || m.rolling || !m.grounded) return;
    vec3 dir = p_push;
    const vec3 along = _flat(p_pusher_velocity);
    if (along != vec3(0.0f)) {
        vec3 side = p_push - along * dot(p_push, along);
        if (length(side) < 0.05f) side = vec3(along.z, 0.0f, -along.x) * ((r_agent.body->entity.index & 1u) ? 0.3f : -0.3f);
        dir = _flat(p_push + side * CONTACT_YIELD);
        if (dir == vec3(0.0f)) dir = p_push;
    }
    const float duration = level == MoveReact::SHOVE ? (m.player ? REACT_PLAYER_TIME : REACT_SHOVE_TIME) : REACT_BUMP_TIME;
    const float speed = std::min(p_severity * REACT_STEP_GAIN, REACT_STEP_MAX);
    if (level > m.react || m.react_time < REACT_REFRESH) {
        m.react = level;
        m.react_time = duration;
        m.react_length = duration;
        m.react_speed = speed;
        m.react_dir = dir;
    } else {
        const vec3 merged = _flat(m.react_dir + dir);
        if (merged != vec3(0.0f)) m.react_dir = merged;
        m.react_speed = std::max(m.react_speed, speed);
    }
    m.react_from = p_from;
}

void MovementSystem::_contacts(Scene& r_world, float p_dt)
{
    _agents.clear();
    _cells.clear();
    float cell = CONTACT_CELL;
    for (auto& [k, body] : bodies) {
        body.separate = vec3(0.0f);
        if (!body.landed || !r_world.valid(body.entity) || r_world.has<DisabledTag>(body.entity)) continue;
        MovementComponent* move = r_world.try_get<MovementComponent>(body.entity);
        const TransformComponent* transform = r_world.try_get<TransformComponent>(body.entity);
        if (!move || !transform || !move->simulated) continue;
        Agent agent;
        agent.body = &body;
        agent.move = move;
        agent.position = transform->position;
        agent.inv_mass = move->mantling ? 0.0f : 1.0f / std::max(move->mass, 1.0f);
        _agents.push_back(agent);
        cell = std::max(cell, move->radius * 2.0f);
    }

    auto key = [](int32_t p_x, int32_t p_z) { return ((uint64_t)(uint32_t)p_x << 32) | (uint64_t)(uint32_t)p_z; };
    auto grid = [&](float p_v) { return (int32_t)std::floor(p_v / cell); };
    for (uint32_t i = 0; i < (uint32_t)_agents.size(); i++) _cells.emplace_back(key(grid(_agents[i].position.x), grid(_agents[i].position.z)), i);
    std::sort(_cells.begin(), _cells.end());

    for (uint32_t i = 0; _agents.size() > 1 && i < (uint32_t)_agents.size(); i++) {
        Agent& a = _agents[i];
        const int32_t cx = grid(a.position.x);
        const int32_t cz = grid(a.position.z);
        for (int32_t dx = -1; dx <= 1; dx++) {
            for (int32_t dz = -1; dz <= 1; dz++) {
                const uint64_t k = key(cx + dx, cz + dz);
                for (auto it = std::lower_bound(_cells.begin(), _cells.end(), std::make_pair(k, 0u)); it != _cells.end() && it->first == k; ++it) {
                    if (it->second <= i) continue;
                    Agent& b = _agents[it->second];
                    const float reach = a.move->radius + b.move->radius;
                    const vec3 d(b.position.x - a.position.x, 0.0f, b.position.z - a.position.z);
                    const float dist2 = dot(d, d);
                    if (dist2 >= reach * reach) continue;
                    if (b.position.y > a.position.y + a.move->height || a.position.y > b.position.y + b.move->height) continue;
                    const float w = a.inv_mass + b.inv_mass;
                    if (w <= 0.0f) continue;
                    const float dist = std::sqrt(dist2);
                    const vec3 n = dist > 1e-4f ? d / dist : vec3(std::sin(a.move->facing), 0.0f, std::cos(a.move->facing));
                    const float pen = reach - dist;
                    const vec3 sep = n * (pen * CONTACT_SEPARATE);
                    a.body->separate -= sep * (a.inv_mass / w);
                    b.body->separate += sep * (b.inv_mass / w);

                    const vec3 va(a.move->velocity.x, 0.0f, a.move->velocity.z);
                    const vec3 vb(b.move->velocity.x, 0.0f, b.move->velocity.z);
                    const float closing = dot(va - vb, n);
                    float dv_a = 0.0f;
                    float dv_b = 0.0f;
                    if (closing > 0.0f) {
                        const float j = closing * CONTACT_FIRMNESS / w;
                        dv_a = j * a.inv_mass;
                        dv_b = j * b.inv_mass;
                        a.move->velocity -= n * dv_a;
                        b.move->velocity += n * dv_b;
                    }
                    const float drive_a = std::max(dot(va, n), 0.0f);
                    const float drive_b = std::max(-dot(vb, n), 0.0f);
                    const float drive = drive_a + drive_b;
                    const float to_b = drive > 1e-3f ? drive_a / drive : 0.5f;
                    const float brush = pen / std::max(reach, 1e-3f) * CONTACT_BRUSH_LEAN;
                    a.lean -= n * brush;
                    b.lean += n * brush;
                    a.lean += n * (dv_a * to_b * CONTACT_BARGE_LEAN);
                    b.lean -= n * (dv_b * (1.0f - to_b) * CONTACT_BARGE_LEAN);
                    _hit(b, n, va, a.position, dv_b * to_b);
                    _hit(a, -n, vb, b.position, dv_a * (1.0f - to_b));
                }
            }
        }
    }

    const float attack = std::clamp(p_dt * CONTACT_LEAN_ATTACK, 0.0f, 1.0f);
    const float decay = std::exp(-CONTACT_LEAN_DECAY * p_dt);
    for (Agent& agent : _agents) {
        vec3& current = agent.move->contact_lean;
        vec3 target(agent.lean.x, 0.0f, agent.lean.z);
        const float len = length(target);
        if (len > CONTACT_LEAN_MAX) target *= CONTACT_LEAN_MAX / len;
        if (std::min(len, CONTACT_LEAN_MAX) > length(current)) current += (target - current) * attack;
        else current *= decay;
    }
}

void MovementSystem::_stagger(const vec3& p_position, MovementComponent& r_move, float p_dt) const
{
    r_move.staggering = false;
    if (r_move.react_time <= 0.0f || r_move.mantling || r_move.rolling) {
        r_move.react = MoveReact::NONE;
        r_move.react_time = 0.0f;
        return;
    }
    r_move.react_time = std::max(r_move.react_time - p_dt, 0.0f);
    const float t = r_move.react_length > 0.0f ? r_move.react_time / r_move.react_length : 0.0f;
    const float speed = r_move.react_speed * t;
    if (speed > 0.05f) {
        const bool run = speed > r_move.walk_speed;
        r_move.want_gait = run ? MoveGait::RUN : MoveGait::WALK;
        r_move.want_move = r_move.react_dir * std::min(speed / std::max(run ? r_move.run_speed : r_move.walk_speed, 0.1f), 1.0f);
    } else {
        r_move.want_move = vec3(0.0f);
    }
    const vec3 forward(std::sin(r_move.facing), 0.0f, std::cos(r_move.facing));
    const vec3 toward = _flat(r_move.react_from - p_position);
    r_move.want_look = t < 0.5f && toward != vec3(0.0f) ? toward : forward;
    r_move.staggering = true;
}

void MovementSystem::update(GameSession& r_session, float p_dt)
{
    if (!r_session.world || !physics || !physics->physics.initialized() || p_dt <= 0.0f) return;
    PhysicsWorld& pw = physics->physics;
    Scene& world = *r_session.world;
    const vec3 focus = physics->focus;
    const float gravity = world.physics.gravity;
    _contacts(world, p_dt);
    for (auto& [k, body] : bodies) body.seen = false;

    world.view<TransformComponent, MovementComponent>(Exclude<DisabledTag>{}, [&](Entity p_entity, TransformComponent& r_transform, MovementComponent& r_move) {
        const vec3 position = r_transform.position;
        if (!r_move.facing_ready) {
            const vec3 forward = r_transform.rotation * vec3(0.0f, 0.0f, 1.0f);
            r_move.facing = std::atan2(forward.x, forward.z);
            r_move.target_facing = r_move.facing;
            r_move.facing_ready = true;
        }
        r_move.jump_buffer = std::max(r_move.jump_buffer - p_dt, 0.0f);
        r_move.jump_lock = std::max(r_move.jump_lock - p_dt, 0.0f);
        if (r_move.player) _player_input(r_session, world, p_entity, r_move);
        else if (r_move.wander) _wander(pw, p_entity, position, r_move, p_dt);
        _stagger(position, r_move, p_dt);

        const uint64_t k = PhysicsSystem::key(p_entity);
        auto it = bodies.find(k);
        const float range = length(position - focus);
        if (!r_move.player && range > PhysicsSystem::STREAM_UNLOAD) {
            if (it != bodies.end()) {
                pw.destroy_character(it->second.id);
                bodies.erase(it);
            }
            r_move.simulated = false;
            r_move.velocity = vec3(0.0f);
            return;
        }
        if (it == bodies.end()) {
            if (!r_move.player && range > PhysicsSystem::STREAM_LOAD) {
                r_move.simulated = false;
                return;
            }
            Body body;
            body.entity = p_entity;
            body.id = pw.create_character(position, r_move.radius, r_move.height, r_move.max_slope);
            body.radius = r_move.radius;
            body.height = r_move.height;
            body.max_slope = r_move.max_slope;
            if (!body.id.valid()) return;
            it = bodies.emplace(k, body).first;
        }
        Body& body = it->second;
        body.seen = true;
        const float height = r_move.want_crouch ? std::min(r_move.crouch_height, r_move.height) : r_move.height;
        if (body.radius != r_move.radius || body.height != height) {
            if (pw.set_character_shape(body.id, r_move.radius, height)) {
                body.radius = r_move.radius;
                body.height = height;
            }
        }
        r_move.crouching = body.height < r_move.height;
        if (body.max_slope != r_move.max_slope) {
            pw.set_character_max_slope(body.id, r_move.max_slope);
            body.max_slope = r_move.max_slope;
        }

        const CameraComponent* cam = world.try_get<CameraComponent>(p_entity);
        r_move.strafing = r_move.strafe || r_move.staggering || (r_move.player && cam && cam->type == CameraType::FIRST_PERSON);

        if (r_move.mantle_sync) {
            pw.set_character_position(body.id, r_transform.position);
            r_move.mantle_sync = false;
        }
        if (r_move.mantling) {
            pw.set_character_position(body.id, r_transform.position);
            r_move.velocity = vec3(0.0f);
            r_move.grounded = true;
            r_move.air_time = 0.0f;
            r_move.jump_buffer = 0.0f;
            r_transform.rotation = angleAxis(r_move.facing, MOVE_UP);
            r_move.simulated = true;
            return;
        }
        if (world.has<CharacterComponent>(p_entity) && !r_move.rolling) {
            const vec3 want_dir = _flat(r_move.want_move);
            const bool pressed = r_move.jump_buffer > 0.0f && (r_move.grounded || r_move.air_time < COYOTE_TIME);
            const bool catching = !r_move.grounded && want_dir != vec3(0.0f) && r_move.velocity.y < MANTLE_AIR_RISE && r_move.air_time > MANTLE_AIR_DELAY;
            const bool vaulting = !pressed && r_move.grounded && !r_move.crouching && want_dir != vec3(0.0f) && length(vec2(r_move.velocity.x, r_move.velocity.z)) > MANTLE_AUTO_SPEED;
            if (pressed || catching || vaulting) {
                const vec3 dir = want_dir != vec3(0.0f) ? want_dir : vec3(std::sin(r_move.facing), 0.0f, std::cos(r_move.facing));
                Ledge ledge;
                const bool chosen = pressed || catching;
                bool found = _ledge(pw, position, dir, r_move, pressed || !catching ? MANTLE_MIN : MANTLE_AIR_MIN, chosen ? MANTLE_MAX : MANTLE_AUTO_MAX, ledge);
                if (found && !chosen) found = dot(want_dir, vec3(std::sin(ledge.facing), 0.0f, std::cos(ledge.facing))) >= MANTLE_AUTO_ALIGN;
                if (found) {
                    r_move.mantle_request = true;
                    r_move.mantling = true;
                    r_move.mantle_start = position;
                    r_move.mantle_target = ledge.target;
                    r_move.mantle_facing = ledge.facing;
                    r_move.mantle_height = ledge.height;
                    r_move.mantle_turn = std::atan2(std::sin(r_move.facing - ledge.facing), std::cos(r_move.facing - ledge.facing));
                    r_move.facing = ledge.facing;
                    r_move.target_facing = ledge.facing;
                    r_move.velocity = vec3(0.0f);
                    r_move.jump_buffer = 0.0f;
                    r_move.want_crouch = false;
                    r_move.pivoting = false;
                    r_transform.rotation = angleAxis(r_move.facing, MOVE_UP);
                    r_move.simulated = true;
                    return;
                }
            }
        }

        if (!body.landed) {
            PhysicsHit hit;
            if (!pw.raycast(position + MOVE_UP * (r_move.height * 0.5f), -MOVE_UP, GROUND_PROBE, hit)) {
                r_move.simulated = false;
                return;
            }
        }

        const vec3 want(r_move.want_move.x, 0.0f, r_move.want_move.z);
        const float mag = std::min(length(want), 1.0f);
        const bool moving = mag > 0.01f;
        const vec3 look = _flat(r_move.want_look);
        vec3 horizontal(r_move.velocity.x, 0.0f, r_move.velocity.z);
        float speed = length(horizontal);
        const bool steering = r_move.speed_scale > 0.5f;
        if (steering && r_move.strafing && look != vec3(0.0f)) r_move.target_facing = std::atan2(look.x, look.z);
        else if (steering && moving && speed > PIVOT_SPEED && !r_move.pivoting) r_move.target_facing = std::atan2(horizontal.x, horizontal.z);
        else if (steering && moving && !r_move.pivoting) r_move.target_facing = std::atan2(want.x, want.z);

        float gait_speed = r_move.crouching ? r_move.crouch_speed : r_move.gait_speed(r_move.want_gait);
        if (!r_move.crouching && r_move.want_gait == MoveGait::SPRINT && moving && r_move.strafing) {
            const vec3 ahead(std::sin(r_move.target_facing), 0.0f, std::cos(r_move.target_facing));
            const float forward = std::max(dot(normalize(want), ahead), 0.0f);
            gait_speed = r_move.run_speed + (r_move.sprint_speed - r_move.run_speed) * forward;
        }
        const float target_speed = moving ? mag * gait_speed * std::clamp(r_move.speed_scale, 0.0f, 1.0f) : 0.0f;
        r_move.speed_scale = 1.0f;
        const float grip = r_move.foot_planted ? 1.0f : AIR_GRIP;
        const vec3 desired = moving ? normalize(want) * target_speed : vec3(0.0f);
        vec3 drift = desired - horizontal;
        {
            const float rate = dot(desired, desired) >= dot(horizontal, horizontal) ? r_move.acceleration : r_move.deceleration;
            const float step = rate * p_dt;
            const float drift_len = length(drift);
            if (drift_len > step) drift *= step / drift_len;
        }
        const vec3 floaty = horizontal + drift;
        if (moving && speed > PIVOT_SPEED) {
            const vec3 dir = horizontal / speed;
            const vec3 want_dir = normalize(want);
            const float cos_angle = dot(dir, want_dir);
            if (cos_angle < std::cos(glm::radians(PIVOT_ANGLE))) r_move.pivoting = true;
            else if (cos_angle > std::cos(glm::radians(PIVOT_ANGLE - PIVOT_HYSTERESIS))) r_move.pivoting = false;
            if (r_move.pivoting) {
                speed = std::max(speed - r_move.brake * grip * p_dt, 0.0f);
                horizontal = dir * speed;
            } else {
                const float angle = std::atan2(dir.z * want_dir.x - dir.x * want_dir.z, cos_angle);
                const float max_turn = glm::radians(r_move.redirect_rate) * grip * p_dt;
                const vec3 turned = angleAxis(std::clamp(angle, -max_turn, max_turn), MOVE_UP) * dir;
                const float rate = (target_speed >= speed ? r_move.acceleration : r_move.deceleration) * grip;
                speed = target_speed >= speed ? std::min(speed + rate * p_dt, target_speed) : std::max(speed - rate * p_dt, target_speed);
                horizontal = turned * speed;
            }
            horizontal = mix(floaty, horizontal, std::clamp(r_move.responsiveness, 0.0f, 1.0f));
        } else {
            r_move.pivoting = false;
            horizontal = floaty;
        }
        if (!r_move.grounded) {
            horizontal = vec3(r_move.velocity.x, 0.0f, r_move.velocity.z);
            vec3 steer = desired - horizontal;
            const float step = r_move.acceleration * std::clamp(r_move.air_control, 0.0f, 1.0f) * p_dt;
            const float steer_len = length(steer);
            if (steer_len > step) steer *= step / steer_len;
            if (moving) horizontal += steer;
            r_move.pivoting = false;
        }
        if (r_move.rolling) {
            horizontal = vec3(0.0f);
            r_move.pivoting = false;
        }
        if (r_move.grounded) r_move.air_time = 0.0f;
        else r_move.air_time += p_dt;
        float vertical = r_move.grounded ? 0.0f : r_move.velocity.y - gravity * p_dt;
        if (r_move.jump_buffer > 0.0f && r_move.jump_lock <= 0.0f && !r_move.rolling && (r_move.grounded || r_move.air_time < COYOTE_TIME)) {
            vertical = std::sqrt(2.0f * std::max(gravity, 0.0f) * std::max(r_move.jump_height, 0.0f));
            r_move.grounded = false;
            r_move.jump_buffer = 0.0f;
            r_move.jump_lock = JUMP_LOCK;
            r_move.air_time = COYOTE_TIME;
            r_move.fall_speed = 0.0f;
            r_move.jumped = true;
            r_move.want_crouch = false;
        }
        const bool was_grounded = r_move.grounded;

        const vec3 root = vec3(r_move.root_motion.x, 0.0f, r_move.root_motion.z) / p_dt;
        r_move.root_motion = vec3(0.0f);
        PhysicsCharacterMove move;
        const vec3 separate = body.separate;
        body.separate = vec3(0.0f);
        move.velocity = vec3(horizontal.x + root.x + separate.x, vertical, horizontal.z + root.z + separate.z);
        move.step_up = r_move.step_up;
        move.stick_down = r_move.grounded ? move.stick_down : 0.0f;
        PhysicsCharacterResult result;
        if (!pw.move_character(body.id, move, p_dt, result)) return;
        r_move.grounded = result.on_ground && !(r_move.jump_lock > 0.0f && result.velocity.y > 0.01f);
        body.landed = body.landed || result.on_ground || result.on_steep_ground;
        r_move.velocity = result.velocity - root - separate;
        if (!r_move.grounded) r_move.fall_speed = std::max(r_move.fall_speed, -r_move.velocity.y);
        if (r_move.grounded && !was_grounded) {
            r_move.land_speed = r_move.fall_speed;
            r_move.fall_speed = 0.0f;
        }
        if (r_move.grounded && r_move.velocity.y < 0.0f) r_move.velocity.y = 0.0f;

        if (length(result.position - position) > TELEPORT_DISTANCE + length(move.velocity) * p_dt) {
            pw.set_character_position(body.id, position);
        } else {
            r_transform.position = result.position;
        }
        r_move.ground_distance = -1.0f;
        if (!r_move.grounded && r_move.velocity.y < 0.0f) {
            PhysicsHit ground;
            if (pw.raycast(r_transform.position + MOVE_UP * LAND_PROBE_UP, -MOVE_UP, LAND_PROBE + LAND_PROBE_UP, ground)) r_move.ground_distance = std::max(ground.distance - LAND_PROBE_UP, 0.0f);
        }

        const bool turn_in_place = world.has<CharacterComponent>(p_entity);
        if (!r_move.rolling && r_move.grounded && (moving || !turn_in_place)) {
            const float delta = _wrap_angle(r_move.target_facing - r_move.facing);
            const float max_turn = glm::radians(r_move.turn_rate) * p_dt;
            r_move.facing = _wrap_angle(r_move.facing + std::clamp(delta, -max_turn, max_turn));
        }
        r_transform.rotation = angleAxis(r_move.facing, MOVE_UP);
        r_move.simulated = true;
    });

    for (auto it = bodies.begin(); it != bodies.end();) {
        if (it->second.seen) {
            ++it;
            continue;
        }
        pw.destroy_character(it->second.id);
        it = bodies.erase(it);
    }
}

}
