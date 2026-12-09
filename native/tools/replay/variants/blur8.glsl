    if (hole != 0.0)
    {
        // the light blur patch alone (3 and 10 eye px into the far surface x -12, -4, 4, 12 4K rows): 8 points, half
        // the tree's
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = 0; j < 4; ++j)
        {
            const float rr = -12.0 + 8.0 * float(j);
            gf_tap(q0, ex, dv, mm + hole * 3.0, rr, hole_cut, 1.0, sum, n);
            gf_tap(q0, ex, dv, mm + hole * 10.0, rr, hole_cut, 1.0, sum, n);
        }
        c = n > 0.0 ? sum / n : frame_at(q);
    }
