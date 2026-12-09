    if (hole != 0.0)
    {
        // the mirror's sample and 4 more along the edge (across the baseline: +-4, +-9 4K rows): 5 points
        const float m = mm + hole * (hole_d + 2.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        gf_tap(q0, ex, dv, m, 0.0, hole_cut, 2.0, sum, n);
        gf_tap(q0, ex, dv, m, -4.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, 4.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, -9.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, 9.0, hole_cut, 1.0, sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
    }
