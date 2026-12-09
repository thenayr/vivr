    if (hole != 0.0)
    {
        // the cone sized by the gap: the 3 x 3 grid around the mirror's sample spaced 0.25 of the gap's whole width
        // (fe x (near - far)) plus 0.5 of the distance from the edge, at most 24 eye px: a thin outline gap stays
        // close to the mirror, a wide one gets a wide soft fill: 9 points
        const float gap = abs(fe) * 2.0 * max(hole_cut - shown, 0.0);
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.25 * gap + 0.5 * hole_d, 24.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int j = -1; j <= 1; ++j)
            for (int i = -1; i <= 1; ++i)
                gf_tap(q0, ex, dv, m + rad * float(i), rad * length(dv) * float(j), hole_cut,
                       (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0), sum, n);
        c = n > 0.0 ? sum / n : frame_at(q);
    }
