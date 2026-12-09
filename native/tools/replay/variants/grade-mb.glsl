    if (hole != 0.0)
    {
        // graded: the mirror beside the far surface, a light blur patch (2 x 4: 3 and 10 eye px into the far
        // surface, -12 .. 12 4K rows) at the nearer surface's edge, mixed by the place across the gap: 9 points
        const float r = gf_rel(hole_d, hole_cut, shown, fe);
        vec4 sm = vec4(0.0), sb = vec4(0.0);
        float nm = 0.0, nb = 0.0;
        gf_tap(q0, ex, dv, mm + hole * (hole_d + 2.0), 0.0, hole_cut, 1.0, sm, nm);
        for (int j = 0; j < 4; ++j)
        {
            const float rr = -12.0 + 8.0 * float(j);
            gf_tap(q0, ex, dv, mm + hole * 3.0, rr, hole_cut, 1.0, sb, nb);
            gf_tap(q0, ex, dv, mm + hole * 10.0, rr, hole_cut, 1.0, sb, nb);
        }
        const vec4 cm = nm > 0.0 ? sm : frame_at(q), cb = nb > 0.0 ? sb / nb : frame_at(q);
        c = mix(cm, cb, r);
    }
