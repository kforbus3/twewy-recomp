// tests/xpair_test.c: LDXP/STXP emulation (runtime/cpu.h ldxp64/stxp64). Build: clang -O1 -march=x86-64-v3 -Iruntime
#include <stdio.h>
#include <stdlib.h>
#include "cpu.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)
int main(void) {
    static Cpu cpu; Cpu *c = &cpu;
    _Alignas(16) uint64_t mem[2] = {0x1111111111111111ull, 0x2222222222222222ull};
    uint64_t a = (uint64_t)(uintptr_t)mem, lo, hi;
    ldxp64(c, a, &lo, &hi);
    CHECK(lo == 0x1111111111111111ull && hi == 0x2222222222222222ull);
    CHECK(mem[0] == 0x1111111111111111ull && mem[1] == 0x2222222222222222ull);  // the CAS read wrote nothing
    CHECK(stxp64(c, a, 3, 4) == 0 && mem[0] == 3 && mem[1] == 4);               // uncontended: succeeds
    CHECK(stxp64(c, a, 5, 6) == 1 && mem[0] == 3);                              // monitor cleared: fails
    ldxp64(c, a, &lo, &hi); mem[1] = 99;                                        // another writer
    CHECK(stxp64(c, a, 7, 8) == 1 && mem[0] == 3 && mem[1] == 99);              // value changed: fails
    _Alignas(16) uint64_t z[2] = {0, 0};
    ldxp64(c, (uint64_t)(uintptr_t)z, &lo, &hi); CHECK(lo == 0 && hi == 0);
    CHECK(stxp64(c, (uint64_t)(uintptr_t)z, ~0ull, 1) == 0 && z[0] == ~0ull && z[1] == 1);
    // 32-bit pair path (lifter: one 64-bit exclusive, Wt low)
    _Alignas(8) uint64_t w = 0xAAAAAAAABBBBBBBBull;
    uint64_t v = ldx64(c, (uint64_t)(uintptr_t)&w);
    CHECK((uint32_t)v == 0xBBBBBBBBu && (uint32_t)(v >> 32) == 0xAAAAAAAAu);
    CHECK(stx64(c, (uint64_t)(uintptr_t)&w, ((uint64_t)0x12345678u << 32) | 0x9ABCDEF0u) == 0 && w == 0x123456789ABCDEF0ull);
    printf(fails ? "xpair: %d FAILED\n" : "xpair: all passed\n", fails);
    return fails != 0;
}
