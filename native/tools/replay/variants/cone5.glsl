    if (hole != 0.0)
    {
        // the cone with 5 points: the mirror's sample and 4 around it at 0.35 of the distance from the edge
        // (at most 10 eye px)
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.35 * hole_d, 10.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        gf_tap(q0, ex, dv, m, 0.0, hole_cut, 2.0, sum, n);
        gf_tap(q0, ex, dv, m - rad, 0.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m + rad, 0.0, hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, -rad * length(dv), hole_cut, 1.0, sum, n);
        gf_tap(q0, ex, dv, m, rad * length(dv), hole_cut, 1.0, sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
    }
