/* THE FOVEA BOX (on unless ps5-fg-vr-fovea-box-off; pending-work C1, perf review 2026-12-09 item 1): phase 1 of the eye pass (a
 * thread a pixel) dispatched only over a box round the fovea in each eye instead of over both whole eyes, where all but
 * the fovea's threads ended at once (block_full). The host sizes the box (here), the shader places it on the fovea
 * word phase 0 latched (vrstereo.comp fbox_place), so both phases see one box. A block the fovea reaches outside the
 * box is drawn by phase 3, a pixel for four: never left undrawn.
 *
 * Used by the module (vr.inc vr_fovea_box). The maths are vrstereo.comp's warp_u / warp_du (lens matching) and
 * fovea() (0 past r + 4 degrees from the gaze). */
#pragma once
#include <math.h>
#include <stdint.h>

#define VR_FBOX_UNIT 32u   /* the box's half sizes are counted in 32 eye px (6 bits each in extras(): at most 63) */
#define VR_FBOX_MARGIN 34.0f /* eye px round the fovea's edge: 2 for a block's corner pixel, 32 for a gaze that moved
                              * between this recording and phase 0's latch */

/* one axis of lens matching s (vrstereo.comp warp_u / warp_du) between tangents -lo and hi, its atans taken once */
struct vr_fbox_axis
{
    float lo, hi, s, t0, t1;
};
static inline vr_fbox_axis vr_fbox_axis_of(float lo, float hi, float s)
{
    return vr_fbox_axis{lo, hi, s, atanf(lo), atanf(hi)};
}
/* the image fraction w that the axis's lens matching puts at tangent t, kept to the image (warp_u's inverse, Newton
 * from the rectilinear fraction: warp_u is monotonic for s <= 1.5; past the image's edge it is not defined) */
static inline float vr_fbox_unwarp(const vr_fbox_axis &a, float t)
{
    const float u = fminf(fmaxf((t + a.lo) / (a.lo + a.hi), 0.0f), 1.0f);
    float w = u;
    if (a.s > 0.0f)
        for (int i = 0; i < 6; i++)
        {
            const float tn = tanf(-a.t0 + w * (a.t0 + a.t1));
            const float wu = w + a.s * ((tn + a.lo) / (a.lo + a.hi) - w);
            const float du = 1.0f + a.s * ((a.t0 + a.t1) * (1.0f + tn * tn) / (a.lo + a.hi) - 1.0f);
            w -= (wu - u) / du;
        }
    return w;
}

/* the box's half sizes for fovea word `word` (vr_gaze_poll: x, y tangents 12 bits each, t x 512 + 2048; bits 24-31 the
 * radius in degrees): hx | hy << 6 in VR_FBOX_UNIT, or 0 = no box (foveation off, or the box would be most of the eye).
 * out_l / in_l / top / bottom: the push constants' tangents; s: lens matching as the shader reads it (flags bits 16-23,
 * hundredths); ew x eh: one eye's image */
static inline uint32_t vr_fovea_box_bits(uint32_t word, float out_l, float in_l, float top, float bottom, float s,
                                         uint32_t ew, uint32_t eh)
{
    const float r = (float)(word >> 24);
    if (r == 0.0f)
        return 0u;
    const float gx = ((float)(word & 0xfffu) - 2048.0f) / 512.0f;
    const float gy = ((float)((word >> 12) & 0xfffu) - 2048.0f) / 512.0f;
    const float gl = sqrtf(gx * gx + gy * gy + 1.0f);
    const float d[3] = {gx / gl, gy / gl, -1.0f / gl};
    /* two unit vectors across the gaze */
    const float ul = sqrtf(d[0] * d[0] + d[2] * d[2]);
    const float u[3] = {-d[2] / ul, 0.0f, d[0] / ul};
    const float v[3] = {d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
    const float R = (r + 4.0f) * 0.017453293f, cr = cosf(R), sr = sinf(R);
    const vr_fbox_axis ay = vr_fbox_axis_of(top, bottom, s);
    float mx = 0.0f, my = 0.0f, ty[32], tx[32];
    for (int k = 0; k < 32; k++)
    { /* the cone's edge, every 11.25 degrees round it */
        const float a = (float)k * 0.19634954f, ca = cosf(a), sa = sinf(a);
        float ray[3];
        for (int i = 0; i < 3; i++)
            ray[i] = d[i] * cr + (u[i] * ca + v[i] * sa) * sr;
        if (ray[2] > -0.05f)
            return 0u; /* the cone reaches past 87 degrees from ahead */
        tx[k] = ray[0] / -ray[2], ty[k] = ray[1] / -ray[2];
    }
    const float cy = vr_fbox_unwarp(ay, -gy) * (float)eh; /* rows run down: tangent top - t from the top */
    for (int k = 0; k < 32; k++)
        my = fmaxf(my, fabsf(vr_fbox_unwarp(ay, -ty[k]) * (float)eh - cy));
    for (int e = 0; e < 2; e++)
    {
        const vr_fbox_axis ax = vr_fbox_axis_of(e == 0 ? out_l : in_l, e == 0 ? in_l : out_l, s);
        const float cx = vr_fbox_unwarp(ax, gx) * (float)ew;
        for (int k = 0; k < 32; k++)
            mx = fmaxf(mx, fabsf(vr_fbox_unwarp(ax, tx[k]) * (float)ew - cx));
    }
    const uint32_t hx = (uint32_t)ceilf((mx + VR_FBOX_MARGIN) / (float)VR_FBOX_UNIT);
    const uint32_t hy = (uint32_t)ceilf((my + VR_FBOX_MARGIN) / (float)VR_FBOX_UNIT);
    if (hx > 63u || hy > 63u || 2u * hx * VR_FBOX_UNIT * 4u > ew * 3u || 2u * hy * VR_FBOX_UNIT * 4u > eh * 3u)
        return 0u; /* over 3/4 of the eye either way: the whole eye */
    return hx | hy << 6;
}
