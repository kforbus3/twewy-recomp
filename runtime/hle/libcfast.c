// The SDK's memcpy / memmove / memset / bzero / memcmp / strlen / strcmp run on the host's (gen.py --hle
// hle_symbols.txt: their generated bodies call these). Recompiled, the SDK's own byte-and-word loops were the game
// thread's hottest code: TWEWY's scene loads spent a quarter of their time in memcpy (perf on the box, 2026-11-29:
// 22.7% of the samples in the 250 ms windows the game thread was busiest - the loading hitches - plus memset).
// Guest addresses are host addresses. AArch64: arguments in x0-x2, the result in x0 (memcmp / strcmp: an int in w0).
#include <stdlib.h>
#include <string.h>
#include "../rt.h"
#include "../hle.h"

#define HLE_EXPORT __attribute__((visibility("default"), used))

// (debug) LARECOMP_MEMCPY_STATS=<n>: memcpy's bytes by caller (lr), the top n logged every 10 s
static int stats_n = -1;
#define STATS 4096
static struct { uint64_t lr, calls, bytes; } stats[STATS];
static uint64_t stats_t0;
static void memcpy_stats(uint64_t lr, uint64_t n) {
    uint32_t h = (uint32_t)((lr >> 2) * 2654435761u) & (STATS - 1);
    for (int k = 0; k < 16; k++, h = (h + 1) & (STATS - 1))
        if (!stats[h].lr || stats[h].lr == lr) { stats[h].lr = lr, stats[h].calls++, stats[h].bytes += n; break; }
    uint64_t now = plat_now_ns();
    if (!stats_t0) stats_t0 = now;
    if (now - stats_t0 < 10000000000ull) return;
    stats_t0 = now;
    uint64_t total = 0;
    for (int i = 0; i < STATS; i++) total += stats[i].bytes;
    LOG("[memcpy] last 10 s: %.1f MB\n", total / 1048576.0);
    for (int r = 0; r < stats_n; r++) {
        int best = -1;
        for (int i = 0; i < STATS; i++) if (stats[i].lr && (best < 0 || stats[i].bytes > stats[best].bytes)) best = i;
        if (best < 0 || !stats[best].bytes) break;
        LOG("[memcpy]   lr %llx: %.1f MB in %llu calls\n", (unsigned long long)stats[best].lr, stats[best].bytes / 1048576.0,
            (unsigned long long)stats[best].calls);
        stats[best].bytes = 0;
    }
    memset(stats, 0, sizeof stats);
}

HLE_EXPORT void hle_memcpy(Cpu *c) {
    if (__builtin_expect(stats_n != 0, 0)) {
        if (stats_n < 0) stats_n = getenv("LARECOMP_MEMCPY_STATS") ? atoi(getenv("LARECOMP_MEMCPY_STATS")) : 0;
        if (stats_n > 0) memcpy_stats(c->x[30], c->x[2]);
    }
    memcpy((void *)(uintptr_t)c->x[0], (const void *)(uintptr_t)c->x[1], (size_t)c->x[2]);
}
HLE_EXPORT void hle_memmove(Cpu *c) { memmove((void *)(uintptr_t)c->x[0], (const void *)(uintptr_t)c->x[1], (size_t)c->x[2]); }
HLE_EXPORT void hle_memset(Cpu *c) { memset((void *)(uintptr_t)c->x[0], (int)(uint8_t)c->x[1], (size_t)c->x[2]); }
HLE_EXPORT void hle_bzero(Cpu *c) { memset((void *)(uintptr_t)c->x[0], 0, (size_t)c->x[1]); }
HLE_EXPORT void hle_memcmp(Cpu *c) {
    int r = memcmp((const void *)(uintptr_t)c->x[0], (const void *)(uintptr_t)c->x[1], (size_t)c->x[2]);
    c->x[0] = (uint32_t)(r < 0 ? -1 : r > 0 ? 1 : 0);
}
HLE_EXPORT void hle_strlen(Cpu *c) { c->x[0] = strlen((const char *)(uintptr_t)c->x[0]); }
HLE_EXPORT void hle_strcmp(Cpu *c) {
    int r = strcmp((const char *)(uintptr_t)c->x[0], (const char *)(uintptr_t)c->x[1]);
    c->x[0] = (uint32_t)(r < 0 ? -1 : r > 0 ? 1 : 0);
}
