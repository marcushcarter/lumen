#ifndef HEIGHTFIELD_INFO_GLSL
#define HEIGHTFIELD_INFO_GLSL

layout(buffer_reference, scalar) readonly buffer HeightfieldInfo {
    uint textures[4];
    vec4 area[4];
    vec4 axis[4];
    vec4 params;
    vec4 fade;
    vec4 blend;
};

#endif
