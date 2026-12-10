// The game code library's build level and id. The library (runtime/gamelib.h) is built with `make` from the player's
// own game files (README.md): `make gen` turns exefs/main and exefs/sdk into C, `make` compiles it.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// The game code's x86-64 level for this CPU: 3 with AVX2, FMA and BMI2 (built -march=x86-64-v3, as the Makefile's
// GENARCH), else 2 (x86-64-v2: SSE4.2 - slower, the ARM fused multiply-adds done in software); 0 on other CPUs.
// LARECOMP_CPU_LEVEL=2 pretends (tests).
int gamebuild_x86_level(void);
// The id file's text for a library built for this CPU: GAMELIB_ID, "-v2" after it for an x86-64-v2 build
// (make GENARCH=-march=x86-64-v2, its .id written with "-v2" after it)
const char *gamebuild_expected_id(void);

// True when the library at path is one this build loads: built with its GAMELIB_ID (the id file next to it; not
// loaded). In runtime/gamelib.c, declared here because gamelib.h is part of GAMELIB_ID.
bool gamelib_current(const char *path);

#ifdef __cplusplus
}
#endif
