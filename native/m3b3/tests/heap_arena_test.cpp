/* Host test for heap.cpp's compile arena and its extra arenas (the arena fix, 2026-12-09). run_heap_tests.sh builds
 * heap.cpp with its allocator renamed (lsfg_malloc, ...) and this file. The console's direct-memory calls are mmap; the
 * "game's heap" is a counting stub. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/mman.h>
#include <vector>

extern "C" {
void *lsfg_malloc(size_t);
void lsfg_free(void *);
void *lsfg_calloc(size_t, size_t);
void *lsfg_realloc(void *, size_t);
void lsfg_heap_init(void *(*)(size_t), void (*)(void *), void *(*)(size_t, size_t), void *(*)(void *, size_t),
                    int (*)(void **, size_t, size_t));
void lsfg_heap_arena(void *base, size_t size);
void lsfg_heap_scope(int delta);
void lsfg_heap_arena_stats(size_t *size, size_t *used, size_t *live, size_t *peak, unsigned long long *allocs,
                           unsigned long long *full);
void lsfg_heap_arena_extra(unsigned long long *game_realloc, unsigned long long *extra_cuts, int *extra_maps,
                           unsigned long long *map_fails, size_t *extra_peak, unsigned long long *game);
int g_kernel_allocs = 0;
int64_t sceKernelGetDirectMemorySize(void) { return INT64_C(0x355600000); }
int32_t sceKernelAllocateDirectMemory(int64_t, int64_t, size_t, size_t, int, int64_t *phys)
{
    g_kernel_allocs++;
    *phys = 0x1000;
    return 0;
}
int32_t sceKernelMapDirectMemory(void **addr, size_t len, int, int, int64_t, size_t)
{
    void *p = mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED)
        return -1;
    *addr = p;
    return 0;
}
}

static int g_sys_mallocs = 0, g_sys_frees = 0;
static void *sys_malloc(size_t n) { g_sys_mallocs++; return std::malloc(n); }
static void sys_free(void *p) { g_sys_frees++; std::free(p); }
static void *sys_calloc(size_t a, size_t b) { g_sys_mallocs++; return std::calloc(a, b); }
static void *sys_realloc(void *p, size_t n) { g_sys_mallocs++; return std::realloc(p, n); }
static int sys_pm(void **m, size_t a, size_t n) { g_sys_mallocs++; return posix_memalign(m, a, n); }

static int fails = 0;
#define CHECK(c, ...)                                                                                              \
    do {                                                                                                           \
        if (!(c)) {                                                                                                \
            fails++;                                                                                               \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            std::printf(__VA_ARGS__);                                                                              \
            std::printf("\n");                                                                                     \
        }                                                                                                          \
    } while (0)

struct extra { unsigned long long game_re, cuts, fails, game; int maps; size_t peak; };
static extra stats()
{
    extra e{};
    lsfg_heap_arena_extra(&e.game_re, &e.cuts, &e.maps, &e.fails, &e.peak, &e.game);
    return e;
}

int main()
{
    lsfg_heap_init(sys_malloc, sys_free, sys_calloc, sys_realloc, sys_pm);
    const size_t arena = 1u << 20; /* a 1 MiB first arena: the extra arenas come in early */
    void *base = mmap(nullptr, arena, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    lsfg_heap_arena(base, arena);

    /* outside a scope small blocks go to the game's heap, as before */
    void *out = lsfg_malloc(100);
    CHECK(g_sys_mallocs == 1, "outside a scope: not the game's heap");
    void *old = lsfg_malloc(200); /* a game-heap block made before the scope, grown inside it below */

    lsfg_heap_scope(1);
    /* 3 MiB of 4 KiB blocks: the first arena (1 MiB), then extra arenas of 16 MiB */
    std::vector<unsigned char *> v;
    for (int i = 0; i < 768; i++) {
        unsigned char *p = (unsigned char *)lsfg_malloc(4000);
        CHECK(p != nullptr, "block %d NULL", i);
        if (!p)
            break;
        memset(p, i & 0xff, 4000);
        v.push_back(p);
    }
    extra e = stats();
    CHECK(g_sys_mallocs == 2, "inside the scope: %d game-heap calls (want none)", g_sys_mallocs - 2);
    CHECK(e.maps == 1 && e.cuts > 0, "extra arenas %d, cuts %llu (want 1, > 0)", e.maps, e.cuts);
    CHECK(g_kernel_allocs == 1, "kernel allocations %d (want 1: one extra arena)", g_kernel_allocs);
    bool intact = true;
    for (size_t i = 0; i < v.size(); i++)
        for (int k = 0; k < 4000; k += 997)
            intact = intact && v[i][k] == (unsigned char)(i & 0xff);
    CHECK(intact, "blocks overlap");
    /* calloc zeroes, realloc keeps the contents across arenas */
    unsigned char *z = (unsigned char *)lsfg_calloc(10, 100);
    bool zero = z != nullptr;
    for (int i = 0; zero && i < 1000; i++)
        zero = z[i] == 0;
    CHECK(zero, "calloc in an extra arena not zeroed");
    unsigned char *g = (unsigned char *)lsfg_realloc(v[700], 100000);
    bool kept = g != nullptr;
    for (int k = 0; kept && k < 4000; k++)
        kept = g[k] == (unsigned char)(700 & 0xff);
    CHECK(kept, "realloc lost the contents");
    v[700] = g;
    /* a game-heap block made before the scope is grown where it lives: counted */
    old = lsfg_realloc(old, 400);
    e = stats();
    CHECK(e.game == 1 && e.game_re == 1, "game heap %llu, of them reallocs %llu (want 1, 1)", e.game, e.game_re);
    /* freed blocks go back to the free lists, extra arena or not, and nothing reaches the game's free */
    const int sf = g_sys_frees;
    for (unsigned char *p : v)
        lsfg_free(p);
    lsfg_free(z);
    CHECK(g_sys_frees == sf, "an arena block reached the game's free");
    size_t size, used, live, peak;
    unsigned long long allocs, full;
    lsfg_heap_arena_stats(&size, &used, &live, &peak, &allocs, &full);
    CHECK(live == 0, "live %zu after freeing everything", live);
    /* reuse: the same requests again come from the free lists, no new arena */
    for (int i = 0; i < 768; i++)
        v[i] = (unsigned char *)lsfg_malloc(4000);
    e = stats();
    CHECK(e.maps == 1 && g_kernel_allocs == 1, "the second round mapped more (%d arenas)", e.maps);
    for (unsigned char *p : v)
        lsfg_free(p);
    /* four extra arenas at most, then the game's heap */
    v.clear();
    for (int i = 0; i < 5 * 4096; i++)
        v.push_back((unsigned char *)lsfg_malloc(4000)); /* ~80 MiB: past 1 + 4 x 16 MiB */
    e = stats();
    CHECK(e.maps == 4, "extra arenas %d (want the cap, 4)", e.maps);
    CHECK(e.game > 1, "past the cap nothing went to the game's heap (%llu)", e.game);
    for (unsigned char *p : v)
        lsfg_free(p);
    lsfg_heap_scope(-1);
    /* after the scope: small blocks to the game's heap again; an extra arena's block can still be freed */
    const int sm = g_sys_mallocs;
    void *after = lsfg_malloc(64);
    CHECK(g_sys_mallocs == sm + 1, "after the scope: not the game's heap");
    lsfg_free(after);
    lsfg_free(out);
    lsfg_free(old);
    std::printf("%s: extra arenas %d, blocks cut there %llu, peak %zu KiB, game heap in the scope %llu\n",
                fails ? "FAILED" : "all heap arena checks passed", e.maps, e.cuts, e.peak >> 10, e.game);
    return fails ? 1 : 0;
}
