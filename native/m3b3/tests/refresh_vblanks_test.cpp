// Host check of loop_label_inline.inc's refresh_known and game_vblanks (run_refresh_vblanks_test.sh extracts both from
// the source): every reading refresh_known accepts counts the same vblanks per game frame as the screen's true rate.
#include <cstdint>
#include <cstdio>

static uint64_t g_tsc_hz = 1000000000ull; // a 1 GHz clock: vb = ticks per vblank
static uint32_t g_game_fps = 0;
#include "/tmp/refresh_vblanks_fns.inc"

int main()
{
    static const double TV[] = {50.0, 59.94, 60.0, 100.0, 119.88, 120.0};
    static const uint32_t FPS[] = {30, 40, 60};
    int bad = 0;
    long checked = 0;
    for (double r : TV)
        for (uint32_t fps : FPS)
        {
            g_game_fps = fps;
            const uint64_t want = game_vblanks((uint64_t)((double)g_tsc_hz / r + 0.5));
            for (int i = -1500; i <= 1500; i++) // readings 1.5 % below .. above, 0.001 % steps
            {
                const uint64_t vb = (uint64_t)((double)g_tsc_hz / (r * (1.0 + i * 0.00001)) + 0.5);
                const double hz = (double)g_tsc_hz / (double)vb; // as measure_refresh sees it
                if (refresh_known(hz) == 0.0)
                    continue; // not accepted: measured again
                const uint64_t got = game_vblanks(vb);
                checked++;
                if (got != want && bad++ < 10)
                    std::printf("FAIL %.2f Hz at %u fps: reading %.3f Hz counts %llu vblanks, the true rate %llu\n", r,
                                fps, hz, (unsigned long long)got, (unsigned long long)want);
            }
        }
    // the known cases: 40 fps on 120 Hz is 3, 30 fps on 60 Hz is 2, 30 on 120 is 4
    g_game_fps = 40;
    bad += game_vblanks(g_tsc_hz / 120) != 3 || game_vblanks((uint64_t)(g_tsc_hz / 119.88)) != 3;
    g_game_fps = 30;
    bad += game_vblanks(g_tsc_hz / 60) != 2 || game_vblanks(g_tsc_hz / 120) != 4;
    bad += refresh_known(217.0) != 0.0 || refresh_known(119.9) != 119.88 || refresh_known(119.97) != 120.0;
    std::printf("%s: %ld readings checked, %d wrong\n", bad ? "FAIL" : "ok", checked, bad);
    return bad ? 1 : 0;
}
