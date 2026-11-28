#pragma once
#include <core/animation/clip_player.h>
#include <core/animation/two_bone_ik.h>
#include <core/assets/lanim.h>
#include <core/assets/llocomotion.h>
#include <core/game/game_session.h>
#include <core/scene/components.h>
#include <core/scene/relevance.h>
#include <core/scene/scene.h>
#include <filesystem>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace lumen {

struct Renderer;
struct Project;

struct LocomotionSystem : GameSystem
{
    LocomotionSystem() { name = "Locomotion"; }

    static constexpr double SET_POLL_S = 1.0;
    static constexpr float START_SPEED = 0.2f;
    static constexpr float IDLE_SPEED = 0.15f;
    static constexpr float MIN_RATE = 0.3f;
    static constexpr float MAX_RATE = 2.0f;
    static constexpr float LEAN_SMOOTH = 6.0f;
    static constexpr float ROOT_MOTION_TURN = 5.0f;
    static constexpr float HIP_SWITCH = 0.25f;
    static constexpr float DIR_SMOOTH = 10.0f;
    static constexpr float DIR_VELOCITY_MIN = 0.5f;
    static constexpr float TURN_BIG = 112.5f;
    static constexpr float TURN_DECIDE = 0.2f;
    static constexpr float TURN_UPGRADE = 0.3f;
    static constexpr float ROTATE_DONE = 5.0f;
    static constexpr float CROUCH_UPPER = 0.7f;
    static constexpr float CROUCH_FASTEST = 0.35f;
    static constexpr float STRIDE_LIFT = 0.5f;
    static constexpr float IMPULSE_MIN_ACCEL = 0.5f;
    static constexpr float IMPULSE_RISE = 6.0f;
    static constexpr float IMPULSE_FALL = 1.5f;
    static constexpr float IMPULSE_ARMS = 0.6f;
    static constexpr float IMPULSE_LEAN = 0.5f;
    static constexpr uint32_t SWING_SAMPLES = 8;
    static constexpr float ROLL_RATE_MIN = 0.8f;
    static constexpr float ROLL_RATE_MAX = 1.5f;
    static constexpr float ROLL_EXIT = 0.7f;
    static constexpr float ROLL_BLEND_OUT = 0.3f;
    static constexpr float ROLL_BLEND_IN = 0.25f;
    static constexpr float ROLL_SPEED_MIN = 3.0f;
    static constexpr float AIR_DELAY = 0.15f;
    static constexpr float JUMP_STILL = 0.5f;
    static constexpr float JUMP_APEX = 1.5f;
    static constexpr float FLAIL_FROM = 5.0f;
    static constexpr float FLAIL_TO = 9.0f;
    static constexpr float FLAIL_RATE_MIN = 0.35f;
    static constexpr float FLAIL_RATE_MAX = 1.2f;
    static constexpr float FLAIL_RATE_RISE = 3.0f;
    static constexpr float FLAIL_RATE_FALL = 0.8f;
    static constexpr float FLAIL_MATCH_MIN = 0.25f;
    static constexpr float FLAIL_MATCH_MAX = 2.0f;
    static constexpr uint32_t FOOT_SPEED_SAMPLES = 8;
    static constexpr float LAND_PREDICT_TIME = 0.3f;
    static constexpr float LAND_PREDICT_WEIGHT = 0.45f;
    static constexpr float LAND_BLEND = 0.3f;
    static constexpr float TAKEOFF_FADE = 0.25f;
    static constexpr float TAKEOFF_KEEP = 0.1f;
    static constexpr float LAND_HEAVY_SPEED = 7.0f;
    static constexpr float LAND_ROLL_SPEED = 9.0f;
    static constexpr float LAND_HEAVY_KEEP = 0.5f;
    static constexpr float LAND_MIN_SPEED = 2.0f;
    static constexpr float LAND_MIN_WEIGHT = 0.35f;
    static constexpr float LAND_FADE_IN = 0.12f;
    static constexpr float LAND_HEAVY_SLOW = 0.6f;
    static constexpr float LAND_STILL = 1.0f;
    static constexpr float MANTLE_SPLIT = 1.4f;
    static constexpr float HEAD_SHOW = 0.35f;
    static constexpr float MANTLE_FALLBACK_TIME = 0.6f;
    static constexpr float MANTLE_ALIGN_TIME = 0.2f;
    static constexpr float MANTLE_BACK = 0.15f;
    static constexpr float MANTLE_BACK_SETTLE = 0.3f;
    static constexpr float MANTLE_SKIP_MAX = 0.6f;
    static constexpr float MANTLE_TURN_TIME = 0.2f;
    static constexpr float MANTLE_BLEND_OUT = 0.25f;
    static constexpr float MANTLE_EXIT = 0.6f;
    static constexpr float MANTLE_TOP_TOLERANCE = 0.05f;
    static constexpr float CUSHION_MIN = 1.0f;
    static constexpr float CUSHION_GAIN = 0.8f;
    static constexpr float CUSHION_MAX = 0.4f;
    static constexpr float CUSHION_FREQ = 10.0f;
    static constexpr float CUSHION_DAMP = 0.6f;
    static constexpr uint32_t LAND_MATCH_SAMPLES = 16;
    static constexpr float LAND_ADDITIVE_MAX = 0.6f;
    static constexpr uint32_t BEYOND_INTERVAL = 8;

    enum class State : uint8_t { IDLE, MOVE, TURN, ROTATE, TRANSITION, ROLL, AIR, MANTLE };

    struct Clip {
        LAnimation anim;
        bool loaded = false;
        float cycle_offset = 0.0f;
        std::unordered_map<Guid, std::vector<vec3>> paths;
    };

    struct Binding {
        std::vector<int32_t> map;
        std::vector<int32_t> uncovered;
        ClipRetarget retarget;
        int32_t root_joint = SKELETON_NO_JOINT;
        bool root_bone = false;
    };

    struct Set {
        LLocomotionSet data;
        bool loaded = false;
        std::filesystem::file_time_type time{};
        double poll = -1.0e9;
        const Clip* slot_clips[LOCO_SLOT_COUNT] = {};
        Guid bound_skeleton;
        const Binding* slot_bindings[LOCO_SLOT_COUNT] = {};
    };

    struct Character {
        Guid skeleton;
        Guid set;
        State state = State::IDLE;
        LocoSlot slot = LocoSlot::IDLE;
        float time = 0.0f;
        float cycle = 0.0f;
        float turn_total = 0.0f;
        float turn_start = 0.0f;
        float turn_wait = 0.0f;
        float turn_clip = 0.0f;
        bool hips_back = false;
        float dir_angle = 0.0f;
        bool foot_down[2] = {};
        bool foot_landed = false;
        bool foot_grip = true;
        bool aligning = false;
        bool crouched = false;
        float crouch_amount = 0.0f;
        float crouch_from = 0.0f;
        float crouch_to = 0.0f;
        float crouch_time = 0.0f;
        float crouch_x = 1.0f;
        float crouch_duration = 0.0f;
        LocoSlot crouch_change = LocoSlot::COUNT;
        std::vector<JointTransform> pair_pose;
        std::vector<uint8_t> upper;
        bool blend_pending = false;
        State sampled = State::IDLE;
        float blend_elapsed = 0.0f;
        float blend_time = 0.0f;
        std::vector<quat> blend_rot;
        std::vector<vec3> blend_pos;
        std::vector<JointTransform> last;
        std::vector<JointTransform> out;
        std::vector<JointTransform> scratch;
        TwoBoneChain legs[2];
        float impulse = 0.0f;
        float roll_rate = 1.0f;
        vec3 roll_velocity = vec3(0.0f);
        float roll_entry = 0.0f;
        LocoSlot takeoff = LocoSlot::COUNT;
        bool air_holding = false;
        bool air_standing = false;
        float flail_clock = 0.0f;
        float flail_rate = -1.0f;
        float flail_feet = -1.0f;
        LocoSlot land = LocoSlot::COUNT;
        float land_time = 0.0f;
        float land_weight = 0.0f;
        std::vector<JointTransform> land_pose;
        std::vector<JointTransform> land_ref;
        std::vector<JointTransform> air_hold;
        float air_clock = 0.0f;
        float cushion = 0.0f;
        float cushion_speed = 0.0f;
        vec3 mantle_last = vec3(0.0f);
        bool mantle_ready = false;
        float mantle_t0 = 0.0f;
        vec3 mantle_shift = vec3(0.0f);
        float yaw_blend = 0.0f;
        float yaw_elapsed = 0.0f;
        float yaw_time = 0.0f;
        float prev_speed = 0.0f;
        std::vector<int32_t> arms;
        std::vector<quat> swing_mean;
        std::vector<JointTransform> impulse_pose;
        int32_t pelvis = SKELETON_NO_JOINT;
        int32_t top = SKELETON_NO_JOINT;
        bool legs_ready = false;
        std::vector<int32_t> lean_chain;
        vec2 lean = vec2(0.0f);
        vec3 prev_velocity = vec3(0.0f);
        float prev_facing = 0.0f;
        bool prev_ready = false;
        float yaw_max = 0.0f;
        bool seen = false;
        bool visible = false;
        std::vector<mat4> globals;
    };

    const Renderer* renderer = nullptr;
    const Project* project = nullptr;
    std::function<std::filesystem::path(Guid)> locate;

    std::unordered_map<Guid, Clip> clips;
    std::unordered_map<Guid, Set> sets;
    std::unordered_map<Guid, LSkeleton> authored;
    std::unordered_map<uint64_t, Binding> bindings;
    std::unordered_map<uint64_t, Character> characters;
    struct Work {
        Entity entity;
        Character* character = nullptr;
        Set* set = nullptr;
        const LSkeleton* skeleton = nullptr;
        Guid skeleton_guid;
        MovementComponent* move = nullptr;
        TransformComponent* transform = nullptr;
        const CameraComponent* camera = nullptr;
        PoseComponent* pose = nullptr;
        bool posing = false;
    };

    RelevanceView _view;
    std::vector<Work> _work;
    std::mutex _mantle_lock;

    void start(GameSession& r_session) override;
    void update(GameSession& r_session, float p_dt) override;
    void stop(GameSession& r_session) override;

    Set* _set(Guid p_guid);
    void _resolve(Set& r_set);
    void _bind(Set& r_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    void _prepare_bindings(Set& r_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    void _write_pose(const Work& p_work);
    const Binding* _slot_binding(const Set& p_set, LocoSlot p_slot, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    const Clip* _clip(Guid p_guid);
    const Binding* _binding(Guid p_clip, const Clip& p_data, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    bool _sample(const Set& p_set, LocoSlot p_slot, const LSkeleton& p_skeleton, Guid p_skeleton_guid, float p_time, std::vector<JointTransform>& r_pose);
    const Clip* _slot_clip(const Set& p_set, LocoSlot p_slot);
    void _evaluate(Character& r_char, MovementComponent* p_move, TransformComponent* r_transform, const CameraComponent* p_camera, const Set& p_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid, float p_dt, bool p_pose);
    bool _wants_pose(const Scene& p_world, Entity p_entity, Character& r_char, uint64_t p_frame) const;
    bool _cycle(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid, const MovementComponent* p_move, float p_dt, bool p_crouch, bool p_advance, bool p_pose, std::vector<JointTransform>& r_pose);
    static bool _one_shot(LocoSlot p_slot);
    const std::vector<vec3>* _mantle_path(Character& r_char, const Set& p_set, LocoSlot p_slot, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    void _dip(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, float p_amount);
    float _match_cycle(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid, const MovementComponent* p_move, float p_speed);
    float _foot_speed(Character& r_char, const Set& p_set, LocoSlot p_slot, const LSkeleton& p_skeleton, Guid p_skeleton_guid, float p_from, float p_to);
    void _effort(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid);
    vec3 _travel(const Set& p_set, LocoSlot p_slot, const LSkeleton& p_skeleton, Guid p_skeleton_guid, float p_time);
    void _push_root(MovementComponent* r_move, const Clip& p_clip, const vec3& p_model_delta, float p_time);
    void _legs(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton);
    void _stride_warp(Character& r_char, const LSkeleton& p_skeleton, std::vector<JointTransform>& r_pose, float p_stride, const vec3& p_dir);
    void _crouch_sample(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, Guid p_skeleton_guid, LocoSlot p_slot, float p_time, bool p_normalized, std::vector<JointTransform>& r_pose);
    void _lean(Character& r_char, const Set& p_set, const LSkeleton& p_skeleton, const MovementComponent* p_move, float p_dt, bool p_pose);
    void _blend(Character& r_char, float p_dt, bool p_pose);
    void _switch(Character& r_char, State p_state, LocoSlot p_slot, const Set& p_set);
    void _clear();
};

}
