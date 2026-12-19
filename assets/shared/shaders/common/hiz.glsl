#ifndef HIZ_GLSL
#define HIZ_GLSL

#extension GL_EXT_samplerless_texture_functions : require
#extension GL_EXT_nonuniform_qualifier : require

layout(set = 0, binding = 0) uniform texture2D u_hiz_textures[];

const int HIZ_TEST_SPAN = 4;

bool _hiz_rect_occluded(uint p_hiz, uint p_mips, vec2 p_screen, vec2 p_lo, vec2 p_hi, float p_nearest)
{
    if (!(p_nearest < 1.0) || any(isnan(p_lo)) || any(isnan(p_hi)) || any(isinf(p_lo)) || any(isinf(p_hi))) return false;
    if (any(lessThan(p_hi, vec2(-1.0))) || any(greaterThan(p_lo, vec2(1.0)))) return true;

    vec2 px_lo = clamp((p_lo * 0.5 + 0.5) * p_screen, vec2(0.0), p_screen - 1.0);
    vec2 px_hi = clamp((p_hi * 0.5 + 0.5) * p_screen, vec2(0.0), p_screen - 1.0);
    ivec2 t_lo = ivec2(px_lo) >> 1;
    ivec2 t_hi = ivec2(px_hi) >> 1;

    int extent = max(t_hi.x - t_lo.x, t_hi.y - t_lo.y);
    int mip = min(extent > 2 ? findMSB(extent - 1) - 1 : 0, int(p_mips) - 1);
    while (mip < int(p_mips) - 1 && any(greaterThan((t_hi >> mip) - (t_lo >> mip), ivec2(HIZ_TEST_SPAN - 1)))) mip++;

    ivec2 size = textureSize(u_hiz_textures[p_hiz], mip);
    ivec2 a = clamp(t_lo >> mip, ivec2(0), size - 1);
    ivec2 b = clamp(t_hi >> mip, a, size - 1);

    float d = 3.402823466e38;
    for (int y = a.y; y <= b.y; y++)
        for (int x = a.x; x <= b.x; x++)
            d = min(d, texelFetch(u_hiz_textures[p_hiz], ivec2(x, y), mip).r);
    return p_nearest < d;
}

bool _hiz_obb_bounds(mat4 p_view_proj, mat4 p_model, vec3 p_center, mat3 p_half_axes, out vec2 r_lo, out vec2 r_hi, out float r_nearest)
{
    mat4 m = p_view_proj * p_model;
    vec4 ax = m * vec4(p_half_axes[0] * 2.0, 0.0);
    vec4 ay = m * vec4(p_half_axes[1] * 2.0, 0.0);
    vec4 az = m * vec4(p_half_axes[2] * 2.0, 0.0);
    vec4 c = m * vec4(p_center - p_half_axes[0] - p_half_axes[1] - p_half_axes[2], 1.0);

    r_lo = vec2(1e30);
    r_hi = vec2(-1e30);
    r_nearest = 0.0;
    for (uint i = 0u; i < 8u; i++) {
        vec4 p = c + (((i & 1u) != 0u) ? ax : vec4(0.0)) + (((i & 2u) != 0u) ? ay : vec4(0.0)) + (((i & 4u) != 0u) ? az : vec4(0.0));
        if (!(p.w > 1e-6)) return false;
        vec3 ndc = p.xyz / p.w;
        r_lo = min(r_lo, ndc.xy);
        r_hi = max(r_hi, ndc.xy);
        r_nearest = max(r_nearest, ndc.z);
    }
    return true;
}

bool _hiz_sphere_axis(vec4 p_center_clip, vec3 p_row, vec3 p_row_w, float p_qa, float p_r2, float p_a, out float r_lo, out float r_hi)
{
    float qb = p_a * p_center_clip.w - p_r2 * dot(p_row, p_row_w);
    float qc = p_a * p_a - p_r2 * dot(p_row, p_row);
    float disc = qb * qb - p_qa * qc;
    if (!(disc >= 0.0)) return false;
    float s = sqrt(disc);
    r_lo = (qb - s) / p_qa;
    r_hi = (qb + s) / p_qa;
    return true;
}

bool _hiz_sphere_bounds(mat4 p_view_proj, vec3 p_center, float p_radius, out vec2 r_lo, out vec2 r_hi, out float r_nearest)
{
    r_lo = vec2(-1e30);
    r_hi = vec2(1e30);
    r_nearest = 1e30;
    if (!(p_radius > 0.0)) return false;
    vec4 cc = p_view_proj * vec4(p_center, 1.0);
    vec3 row_x = vec3(p_view_proj[0][0], p_view_proj[1][0], p_view_proj[2][0]);
    vec3 row_y = vec3(p_view_proj[0][1], p_view_proj[1][1], p_view_proj[2][1]);
    vec3 row_z = vec3(p_view_proj[0][2], p_view_proj[1][2], p_view_proj[2][2]);
    vec3 row_w = vec3(p_view_proj[0][3], p_view_proj[1][3], p_view_proj[2][3]);
    float r2 = p_radius * p_radius;
    float qa = cc.w * cc.w - r2 * dot(row_w, row_w);
    if (!(cc.w > 0.0) || !(qa > 1e-6 * cc.w * cc.w)) return false;
    float z_lo;
    if (!_hiz_sphere_axis(cc, row_x, row_w, qa, r2, cc.x, r_lo.x, r_hi.x)) return false;
    if (!_hiz_sphere_axis(cc, row_y, row_w, qa, r2, cc.y, r_lo.y, r_hi.y)) return false;
    if (!_hiz_sphere_axis(cc, row_z, row_w, qa, r2, cc.z, z_lo, r_nearest)) return false;
    return true;
}

mat3 hiz_aabb_half_axes(vec3 p_extent)
{
    return mat3(vec3(p_extent.x * 0.5, 0.0, 0.0), vec3(0.0, p_extent.y * 0.5, 0.0), vec3(0.0, 0.0, p_extent.z * 0.5));
}

bool hiz_occluded_obb(uint p_hiz, uint p_mips, vec2 p_screen, mat4 p_view_proj, mat4 p_model, vec3 p_center, mat3 p_half_axes, vec3 p_sphere_center, float p_sphere_radius)
{
    vec2 box_lo, box_hi, sph_lo, sph_hi;
    float box_near, sph_near;
    bool box_ok = _hiz_obb_bounds(p_view_proj, p_model, p_center, p_half_axes, box_lo, box_hi, box_near);
    bool sph_ok = _hiz_sphere_bounds(p_view_proj, p_sphere_center, p_sphere_radius, sph_lo, sph_hi, sph_near);
    if (!box_ok && !sph_ok) return false;
    if (!box_ok) return _hiz_rect_occluded(p_hiz, p_mips, p_screen, sph_lo, sph_hi, sph_near);
    if (!sph_ok) return _hiz_rect_occluded(p_hiz, p_mips, p_screen, box_lo, box_hi, box_near);
    vec2 lo = max(box_lo, sph_lo);
    vec2 hi = min(box_hi, sph_hi);
    if (any(greaterThan(lo, hi))) return _hiz_rect_occluded(p_hiz, p_mips, p_screen, box_lo, box_hi, box_near);
    return _hiz_rect_occluded(p_hiz, p_mips, p_screen, lo, hi, min(box_near, sph_near));
}

bool hiz_occluded_bounds(uint p_hiz, uint p_mips, vec2 p_screen, mat4 p_view_proj, mat4 p_model, vec3 p_min, vec3 p_extent, vec3 p_sphere_center, float p_sphere_radius)
{
    return hiz_occluded_obb(p_hiz, p_mips, p_screen, p_view_proj, p_model, p_min + p_extent * 0.5, hiz_aabb_half_axes(p_extent), p_sphere_center, p_sphere_radius);
}

bool hiz_occluded_box(uint p_hiz, uint p_mips, vec2 p_screen, mat4 p_view_proj, mat4 p_model, vec3 p_min, vec3 p_extent)
{
    vec2 lo, hi;
    float nearest;
    if (!_hiz_obb_bounds(p_view_proj, p_model, p_min + p_extent * 0.5, hiz_aabb_half_axes(p_extent), lo, hi, nearest)) return false;
    return _hiz_rect_occluded(p_hiz, p_mips, p_screen, lo, hi, nearest);
}

#endif