#include "launcher_cli.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool path_arg(const char *value, char *out, size_t cap) {
    if (!value || !*value) return false;
    char *full = realpath(value, NULL);
    if (!full) {
        char cwd[4096];
        if (!getcwd(cwd, sizeof cwd)) return false;
        int n = value[0] == '/' ? snprintf(out, cap, "%s", value) : snprintf(out, cap, "%s/%s", cwd, value);
        return n >= 0 && (size_t)n < cap;
    }
    bool fits = strlen(full) < cap;
    if (fits) memcpy(out, full, strlen(full) + 1);
    free(full);
    return fits;
}

int prime_cli_parse(int argc, char **argv, PrimeLaunchOptions *o) {
    memset(o, 0, sizeof *o);
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *value = NULL;
        char *dest = NULL;
        if (!strcmp(a, "--play")) o->play = true;
        else if (!strcmp(a, "--preload-shaders")) o->preload = true;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) o->help = true;
        else {
            static const char *const names[] = {"--data-root"};
            char *paths[] = {o->data_root};
            for (int k = 0; k < 1; k++) {
                size_t n = strlen(names[k]);
                if (!strncmp(a, names[k], n) && (a[n] == '=' || !a[n])) {
                    value = a[n] == '=' ? a + n + 1 : i + 1 < argc ? argv[++i] : NULL;
                    dest = paths[k];
                    break;
                }
            }
            if (!dest && a[0] != '-' && !o->root[0]) dest = o->root, value = a;
            if (!dest || dest[0] || !path_arg(value, dest, sizeof o->root)) {
                fprintf(stderr, "Invalid argument: %s. See --help.\n", a);
                return 2;
            }
        }
    }
    return 0;
}

void prime_cli_help(void) {
    puts("TWEWY Recomp (README.md)\n"
         "  --data-root=<path>   The data folder: extracted/exefs and extracted/romfs (your own game files),\n"
         "                       settings, saves and the log. Default: the current folder when it has\n"
         "                       extracted/ (a source checkout), else ~/.local/share/bros35.\n"
         "  --play               Accepted for older start scripts: the game always starts directly.\n"
         "  --preload-shaders    Builds every shader recorded so far as the game starts.\n"
         "  --help               Show this help.\n");
}
