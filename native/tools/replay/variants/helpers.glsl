// gap fill variants (native/tools/replay/variants): one far-surface sample at m (eye px along the baseline) and r 4K
// px across it (the baseline's normal), weighted w, or 0 where the depth texel there is the nearer surface's (the
// nearest texel: one load, not disparity()'s up to 4 + 5)
void gf_tap(vec2 q0, float ex, vec2 dv, float m, float r, float cut, float w, inout vec4 sum, inout float n)
{
    const vec2 qs = q0 + (m - ex) * dv + r * (vec2(-dv.y, dv.x) / length(dv));
    const float k = imageLoad(dmap, texel_at(qs)).x <= cut ? w : 0.0;
    sum += frame_at(qs) * k;
    n += k;
}
// where this hole pixel is across the gap: 0 beside the far surface it opens onto, 1 at the nearer surface's edge
// (the gap is fe x (near - far) eye px wide; near = 2 cut - far)
float gf_rel(float hole_d, float cut, float far_d, float fe)
{
    return clamp(hole_d / max(abs(fe) * 2.0 * (cut - far_d), 1.0), 0.0, 1.0);
}
