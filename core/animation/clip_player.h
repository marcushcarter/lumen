#pragma once
#include <core/assets/anim.h>
#include <core/assets/mesh.h>
#include <vector>

namespace hh {

struct ClipPlayer
{
    float time = 0.0f;
    float speed = 1.0f;
    bool playing = true;
    bool loop = true;

    void advance(float p_dt, float p_duration);
};

enum class RetargetMode : uint8_t
{
    ANIMATION,
    SKELETON,
    SCALED,
};

struct ClipRetarget
{
    std::vector<RetargetMode> modes;
    std::vector<vec3> translations;
    float scale = 1.0f;

    bool active() const { return !modes.empty(); }
};

struct BoundClip
{
    const Animation* clip = nullptr;
    const std::vector<int32_t>* map = nullptr;
    const ClipRetarget* retarget = nullptr;

    bool valid() const { return clip && map; }
};

void clip_track_map(const Skeleton& p_skeleton, const Animation& p_clip, std::vector<int32_t>& r_map);
void clip_retarget(const Skeleton& p_source, const Skeleton& p_target, const std::vector<int32_t>& p_map, ClipRetarget& r_retarget);
void clip_sample(const BoundClip& p_clip, float p_time, JointTransform* r_local);

}
