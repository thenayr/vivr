    if (hole != 0.0)
    {
        // the mirror, blurred more the deeper into the gap: a 3 x 3 grid around the mirror's sample, its spacing
        // 0.35 of the distance from the edge (at most 10 eye px; across in 4K px the same angle): sharp where the gap
        // meets the far surface, soft at the nearer surface's edge: 9 points
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.35 * hole_d, 10.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                gf_tap(q0, ex, dv, m + rad * float(i), rad * length(dv) * float(j), hole_cut,
                       (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0), sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
    }
