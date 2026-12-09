    if (hole != 0.0)
    {
        // the far surface beside the edge stretched 2x over the gap (the mirror at half the distance), blurred
        // along the edge (0, +-5 4K rows): 3 points
        const float m = mm + hole * (0.5 * hole_d + 2.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        gf_tap(q0, ex, dv, m, 0.0, hole_cut, 2.0, sum, n);
        gf_tap(q0, ex, dv, m, -5.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, 5.0, hole_cut, 1.0, sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
    }
