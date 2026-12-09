#ifndef SCENE_RAY_GLSL
#define SCENE_RAY_GLSL

struct Vertex {
    vec3 position;
    vec3 normal;
    vec3 base;
    float roughness;
    float metallic;
    float offset;
    vec3 emissive;
};

bool trace_vertex(vec3 p_origin, vec3 p_dir, float p_max, out Vertex r_x) {
    r_x = Vertex(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0), 1.0, 0.0, 0.0, vec3(0.0));
    return false;
}

bool trace_occluded(vec3 p_origin, vec3 p_dir, float p_max) {
    return false;
}

#endif
