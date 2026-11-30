#ifndef RT_GI_SURFEL_POSE_GLSL
#define RT_GI_SURFEL_POSE_GLSL

const uint SURFEL_JOINT_ROWS = 6u;

mat4 surfel_pose(mat4 p_model, uint p_joint_base, uint p_bone) {
    if (p_bone == SURFEL_NONE || p_joint_base == SURFEL_NONE) return p_model;
    JointBuffer joints = pc.camera.joints;
    const uint row = (p_joint_base + p_bone) * SURFEL_JOINT_ROWS;
    const mat4 joint = transpose(mat4(joints.data[row], joints.data[row + 1u], joints.data[row + 2u], vec4(0.0, 0.0, 0.0, 1.0)));
    return p_model * joint;
}

#endif
