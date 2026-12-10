// The game code library's build level and id (runtime/gamebuild.h): the library is built with `make` from the player's
// own game files (README.md); runtime/gamelib.c loads it when its id matches.
#include "gamebuild.h"

#include <stdlib.h>

int gamebuild_x86_level(void) {
#if defined(__x86_64__)
    static int level;
    if (!level) {
        const char *e = getenv("LARECOMP_CPU_LEVEL");
        __builtin_cpu_init();
        level = e && atoi(e) == 2 ? 2
              : __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("bmi2") ? 3 : 2;
    }
    return level;
#else
    return 0;
#endif
}

const char *gamebuild_expected_id(void) { return gamebuild_x86_level() == 2 ? GAMELIB_ID "-v2" : GAMELIB_ID; }
