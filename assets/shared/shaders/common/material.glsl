#ifndef MATERIAL_GLSL
#define MATERIAL_GLSL

#extension GL_EXT_buffer_reference : require
#extension GL_EXT_scalar_block_layout : require

const uint TEXTURE_NONE = 0xFFFFFFFFu;
const uint MATERIAL_DEFAULT = 0u;

struct Material {
    uint mask_tex;
    float alpha_cutoff;
    uint flags;
    uint color;
    uint base_tex;
    uint normal_tex;
    uint surface;
};

layout(buffer_reference, scalar) readonly buffer MaterialBuffer { Material data[]; };

uint material_alpha_mode(Material p_m) { return (p_m.flags >> 8u) & 0x3u; }
bool material_two_sided(Material p_m) { return (p_m.flags & (1u << 10u)) != 0u; }
uint material_mask_channel(Material p_m) { return (p_m.flags >> 11u) & 0x3u; }
float material_roughness(Material p_m) { return float(p_m.surface & 0xFFu) * (1.0 / 255.0); }
float material_metallic(Material p_m) { return float((p_m.surface >> 8u) & 0xFFu) * (1.0 / 255.0); }

#endif
