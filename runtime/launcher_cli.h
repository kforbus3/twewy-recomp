// Command-line options (runtime/main.c).
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool play, preload, help;
    char root[4096], data_root[4096];
} PrimeLaunchOptions;

// 0 = parsed, 2 = invalid arguments. Input paths become absolute before rt_paths_init changes cwd.
int prime_cli_parse(int argc, char **argv, PrimeLaunchOptions *out);
void prime_cli_help(void);
// The game files are ready (runtime/ui/launcher.mm): exefs, romfs and the game code built from them
bool prime_game_ready(const char *root);
#ifdef __cplusplus
}
#endif
