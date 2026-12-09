    if (hole != 0.0)
    {
        // cone-xl's radius (0.8 of the distance from the edge, at most 20 eye px) with a fixed spiral of 9 points
        // (golden angle, radius sqrt((k + 0.5) / 9)) in place of the 3 x 3 grid: no two points on one line through
        // the middle, so no diagonal streaks of sheared copies: 9 points
        const float m = mm + hole * (hole_d + 2.0), rad = min(0.8 * hole_d, 20.0);
        vec4 sum = vec4(0.0);
        float n = 0.0;
        for (int k = 0; k < 9; ++k)
        {
            const float a = float(k) * 2.39996, rr = rad * sqrt((float(k) + 0.5) / 9.0);
            gf_tap(q0, ex, dv, m + rr * cos(a), rr * sin(a) * length(dv), hole_cut, 1.0, sum, n);
        }
        c = n > 0.0 ? sum / n : frame_at(q);
    }
