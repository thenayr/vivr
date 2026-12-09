    if (hole != 0.0)
    {
        // the mirror's sample spread 3 x 2: +-3 eye px along the baseline (the inner one kept 2 px off the edge) x
        // -6, 0, +6 4K rows across: 6 points
        const float m0 = mm + hole * max(hole_d - 1.0, 2.0), m1 = mm + hole * (hole_d + 5.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = -1; j <= 1; ++j)
        {
            gf_tap(q0, ex, dv, m0, 6.0 * float(j), hole_cut, 1.0, sum, n);
            gf_tap(q0, ex, dv, m1, 6.0 * float(j), hole_cut, 1.0, sum, n);
        }
        c = n > 0.0 ? sum / n : frame_at(q);
    }
