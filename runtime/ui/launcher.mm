// Before the game boots: its files are checked. There is no start screen - the game boots straight in when they're
// ready; otherwise what is missing is said (the log, and a message box) and the program ends. How to set them up:
// README.md (your own TWEWY -Final Remix- v1.0.0 exefs and romfs in <data root>/extracted, the game code built from
// them with make). Settings are in the in-game menu (F1, or both sticks pressed in).
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/stat.h>

extern "C" {
#include "gamelib.h"
#include "launcher_cli.h"
#include "romfs_build.h"
}

static const uint8_t BUILD_ID[8] = {0x2a, 0x54, 0x08, 0x06, 0x31, 0x98, 0xb6, 0x46};  // TWEWY -Final Remix- v1.0.0 main
#define TWEWY_RECOMP_VERSION "v0.1.0"
extern "C" const char *rt_version(void) { return TWEWY_RECOMP_VERSION; }  // (the log's first line: runtime/main.c)

static bool file_exists(const std::string &p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

// The game files alone ("" = there), without the game code built from them
static std::string check_copied_files(const std::string &root) {
    FILE *f = fopen((root + "/exefs/main").c_str(), "rb");
    if (!f) return "No game files (" + root + "/exefs/main)";
    uint8_t id[8] = {0};
    fseek(f, 0x40, SEEK_SET);
    size_t n = fread(id, 1, 8, f);
    fclose(f);
    if (n != 8 || memcmp(id, BUILD_ID, 8)) return "Wrong game version (needs TWEWY -Final Remix- v1.0.0)";
    if (!file_exists(root + "/romfs/Data/globalgamemanagers")) return "Game data missing (" + root + "/romfs)";
    return "";
}

// The game's own data files all in the romfs folder (runtime/romfs_files.h: their paths' hashes and sizes): "" = yes,
// else how many are missing or cut short, with the first few
static std::string missing_game_data(const std::string &romfs) {
    struct Ctx { std::string names; int n; } c = {"", 0};
    int wrong = 0, missing = romfs_check_files(romfs.c_str(), &wrong, [](void *p, const char *path, long long, unsigned long long) {
        Ctx *c = (Ctx *)p;
        if (c->n++ >= 3) return;
        c->names += (c->names.empty() ? "" : ", ") + std::string(path);
    }, &c);
    if (!missing && !wrong) return "";
    return std::to_string(missing) + " of the game's " + std::to_string(romfs_game_file_count()) + " files missing, " +
           std::to_string(wrong) + " of another size: " + c.names + (missing + wrong > 3 ? "..." : "");
}

// "" = ready to play, else what is wrong
static std::string check_game_files(const std::string &root) {
    std::string why = check_copied_files(root);
    if (!why.empty()) return why;
    std::string m = missing_game_data(root + "/romfs");
    if (!m.empty()) return "Game files incomplete: " + m;
    if (!gamelib_present(root.c_str())) return "Game code not built yet (make gen, then make: README.md)";
    return "";
}

extern "C" bool prime_game_ready(const char *root) { return check_game_files(root).empty(); }

extern "C" void launcher_run(const char *root) {
    std::string why = check_game_files(root);
    if (why.empty()) return;
    std::string msg = why + "\n\nTWEWY Recomp needs your own copy of The World Ends with You -Final Remix- for Nintendo "
                            "Switch, version 1.0.0: its exefs and romfs folders in " + std::string(root) +
                      "/ (in the data folder), and the game code built from them. See README.md.";
    fprintf(stderr, "[launcher] the game can't start: %s\n", why.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "TWEWY Recomp", msg.c_str(), NULL);
    exit(1);
}
