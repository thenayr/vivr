    if (hole != 0.0)
    {
        // the far surface's first clean pixel (2 eye px from the edge) stretched across the gap, as a backward warp
        // with no fill does: 1 point
        vec4 sum = vec4(0.0);
        float n = 0.0;
        gf_tap(q0, ex, dv, mm + hole * 2.0, 0.0, hole_cut, 1.0, sum, n);
        c = n > 0.0 ? sum : frame_at(q);
    }
