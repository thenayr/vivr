    if (hole != 0.0)
    {
        // the stretch, blurred along the edge (0, +-4, +-9 4K rows) and over 2 .. 5 eye px into the far surface:
        // 10 points
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = -2; j <= 2; ++j)
        {
            const float rr = float(j) * (abs(j) == 2 ? 4.5 : 4.0);
            gf_tap(q0, ex, dv, mm + hole * 2.0, rr, hole_cut, 1.0, sum, n);
            gf_tap(q0, ex, dv, mm + hole * 5.0, rr, hole_cut, 1.0, sum, n);
        }
        c = n > 0.0 ? sum / n : frame_at(q);
    }
