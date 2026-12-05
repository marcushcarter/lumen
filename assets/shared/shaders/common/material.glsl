#ifndef MATERIAL_GLSL
#define MATERIAL_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint TEXTURE_NONE = 0xFFFFFFFFu;
const uint MATERIAL_DEFAULT = 0u;

const uint MODEL_DEFAULT_LIT = 0u;
const uint MODEL_UNLIT = 1u;

const uint MATERIAL_FLAG_TWO_SIDED = 1u << 6u;
const uint MATERIAL_FLAG_UV = 1u << 15u;
const uint MATERIAL_FLAG_EMISSIVE = 1u << 16u;

struct Material {
    uint flags;
    uint mask_tex;
    float alpha_cutoff;
    uint color;
    uint base_tex;
    uint normal_tex;
    uint surface;
    uint roughness_tex;
    uint metallic_tex;
    uint ao_tex;
    uint emissive_tex;
    uint emissive_color;
    float emissive_intensity;
    float normal_scale;
};

layout(buffer_reference, scalar) readonly buffer MaterialBuffer { Material data[]; };

uint material_model(Material p_m) { return p_m.flags & 0xFu; }
uint material_alpha_mode(Material p_m) { return (p_m.flags >> 4u) & 0x3u; }
bool material_two_sided(Material p_m) { return (p_m.flags & MATERIAL_FLAG_TWO_SIDED) != 0u; }
uint material_mask_channel(Material p_m) { return (p_m.flags >> 7u) & 0x3u; }
uint material_roughness_channel(Material p_m) { return (p_m.flags >> 9u) & 0x3u; }
uint material_metallic_channel(Material p_m) { return (p_m.flags >> 11u) & 0x3u; }
uint material_ao_channel(Material p_m) { return (p_m.flags >> 13u) & 0x3u; }
bool material_has(Material p_m, uint p_flag) { return (p_m.flags & p_flag) != 0u; }
float material_roughness(Material p_m) { return float(p_m.surface & 0xFFu) * (1.0 / 255.0); }
float material_metallic(Material p_m) { return float((p_m.surface >> 8u) & 0xFFu) * (1.0 / 255.0); }
float material_ao_strength(Material p_m) { return float((p_m.surface >> 16u) & 0xFFu) * (1.0 / 255.0); }

#endif
