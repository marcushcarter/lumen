#pragma once
#include <core/assets/anim.h>
#include <string>
#include <string_view>
#include <vector>

namespace hh {

std::vector<std::string> clip_name_tokens(std::string_view p_name);
void clip_name_tags(std::string_view p_name, ClipMeta& r_meta);
void clip_analyze(Animation& r_clip, const Skeleton* p_skeleton, std::string_view p_name);

}
