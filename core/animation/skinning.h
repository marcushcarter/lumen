#pragma once
#include <core/assets/mesh.h>
#include <vector>

namespace hh {

void rig_joint_map(const Skeleton& p_skeleton, const MeshRig& p_rig, std::vector<int32_t>& r_map);
int32_t skeleton_find_head(const Skeleton& p_skeleton, const char* p_name);
void rig_skin(const std::vector<mat4>& p_skeleton_global, const MeshRig& p_rig, const std::vector<int32_t>& p_map, std::vector<mat4>& r_skin);

}
