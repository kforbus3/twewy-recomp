// Standalone parser tests: no SDL, graphics driver or game content required.
#include "launcher_cli.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    assert(argc == 2);  // fixture directory, including spaces and non-ASCII characters
    PrimeLaunchOptions o;
    char *normal[] = {"twewy", "--play"};
    assert(prime_cli_parse(2, normal, &o) == 0 && o.play);
    char *both[] = {"twewy", "--play", "--preload-shaders"};
    assert(prime_cli_parse(3, both, &o) == 0 && o.play && o.preload);
    char root[8192];
    snprintf(root, sizeof root, "--data-root=%s", argv[1]);
    char *joined[] = {"twewy", root, "--play"};
    assert(prime_cli_parse(3, joined, &o) == 0 && o.data_root[0] && o.play);
    char *split[] = {"twewy", "--data-root", argv[1]};
    assert(prime_cli_parse(3, split, &o) == 0 && o.data_root[0]);
    char *help[] = {"twewy", "--help"};
    assert(prime_cli_parse(2, help, &o) == 0 && o.help);
    char *missing[] = {"twewy", "--data-root"};
    assert(prime_cli_parse(2, missing, &o) == 2);
    char *duplicate[] = {"twewy", root, root};
    assert(prime_cli_parse(3, duplicate, &o) == 2);
    char *keys_only[] = {"twewy", "--keys=missing.keys"};  // (no keys options: the game files are read as extracted)
    assert(prime_cli_parse(2, keys_only, &o) == 2);
    char *unknown[] = {"twewy", "--unknown"};
    assert(prime_cli_parse(2, unknown, &o) == 2);
    puts("CLI parser tests passed.");
    return 0;
}
