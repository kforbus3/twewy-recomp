// regionrace.c: the kernel's memory-region table (runtime/kernel.c before 1cfb994) under the access pattern TWEWY makes:
// one guest thread maps / unmaps alias stacks (svcMapMemory / svcUnmapMemory = region_add / region_remove) while another
// asks svcQueryMemory about an address inside a stack that stays mapped (nn::os AddressSpaceAllocator::CheckGuardSpace
// before placing a new stack). Counts the answers that call the live stack FREE. LOCKED=1 adds the 1cfb994 mutex.
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { uint64_t addr, size; uint32_t type, perm; } Region;
static Region regions[1024];
static volatile int nregions;
static int locked;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
#define L() do { if (locked) pthread_mutex_lock(&lock); } while (0)
#define U() do { if (locked) pthread_mutex_unlock(&lock); } while (0)

static void region_add(uint64_t addr, uint64_t size, uint32_t type, uint32_t perm) {  // (verbatim, + lock)
    L();
    int i = nregions++;
    while (i > 0 && regions[i - 1].addr > addr) { regions[i] = regions[i - 1]; i--; }
    regions[i] = (Region){addr, size, type, perm};
    U();
}
static void region_remove(uint64_t addr) {
    L();
    for (int i = 0; i < nregions; i++) {
        if (regions[i].addr == addr) {
            memmove(&regions[i], &regions[i + 1], (nregions - i - 1) * sizeof(Region));
            nregions--;
            break;
        }
    }
    U();
}
static void query_memory(uint64_t addr, uint64_t *info) {  // (verbatim, + lock)
    L();
    uint64_t prev_end = 0;
    memset(info, 0, 40);
    for (int i = 0; i < nregions; i++) {
        Region *r = &regions[i];
        if (addr >= r->addr && addr < r->addr + r->size) { info[0] = r->addr, info[1] = r->size, info[2] = r->type, info[3] = r->perm; U(); return; }
        if (addr < r->addr) { info[0] = prev_end, info[1] = r->addr - prev_end; U(); return; }
        prev_end = r->addr + r->size;
    }
    info[0] = prev_end, info[1] = (1ull << 39) - prev_end;
    U();
}

#define STACK_BASE 0x7200000000ull
static volatile int stop;
static void *mapper(void *a) {  // stacks come and go below and above the live one
    (void)a;
    uint64_t k = 0;
    while (!stop) {
        uint64_t at = STACK_BASE + ((k * 0x9E3779B97F4A7C15ull) >> 40 & 0x3FF) * 0x100000;  // (pseudo-random 1 MB slots)
        if (at == STACK_BASE + 0x200 * 0x100000) at += 0x100000;
        region_add(at, 0x100000, 0xB, 3);
        region_remove(at);
        k++;
    }
    return NULL;
}
int main(int argc, char **argv) {
    locked = argc > 1 && atoi(argv[1]);
    region_add(0x7000000000ull, 0x10000000, 3, 5);       // (code)
    region_add(0x7240000000ull, 0xC9400000, 5, 3);       // (heap)
    for (int i = 0; i < 40; i++) region_add(STACK_BASE + 0x300000000ull / 0x100 * 0 + (uint64_t)(0x300 + i) * 0x100000, 0x100000, 0xB, 3);
    uint64_t live = STACK_BASE + 0x200 * 0x100000;      // the stack that stays mapped
    region_add(live, 0x100000, 0xB, 3);
    pthread_t t;
    pthread_create(&t, NULL, mapper, NULL);
    uint64_t q = 0, free_answers = 0, info[5];
    for (; q < 20000000; q++) {
        query_memory(live + 0x8000, info);
        if (info[2] != 0xB) free_answers++;
    }
    stop = 1;
    pthread_join(t, NULL);
    printf("%s: %llu queries about a live stack, %llu answered it was not mapped\n", locked ? "locked (1cfb994)" : "unlocked (before)",
           (unsigned long long)q, (unsigned long long)free_answers);
    return 0;
}
