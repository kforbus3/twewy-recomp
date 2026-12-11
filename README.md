# TWEWY Recomp

*The World Ends with You -Final Remix-* (Nintendo Switch, 2018) statically recompiled to run natively on a PC, with
full gamepad controls for a game that was made for a touch screen and Joy-Con pointer.

> **No game files are included.** This repository holds no game code, game data, file names, text, art, audio or
> fonts of the game - not in its files and not in its history. You need your own copy of *The World Ends with You
> -Final Remix-* for Nintendo Switch, version 1.0.0, dumped from your own console. Without it nothing here builds a
> playable program.

## What this is

A static recompiler translates a game's machine code ahead of time into C, which a normal compiler then builds for
your PC. Here that happens on your machine, from your own game files: `tools/gen.py` reads the game's ARM64 code
from your `exefs` and writes it out as C (about 107,000 functions), and the build compiles that into a game library.
The rest is the runtime that stands in for the Switch around that code:

- a stand-in for the Switch's operating system services (files, audio, controllers, saves),
- a renderer that turns the Switch's graphics API (NVN) into Vulkan,
- video playback for the game's movies (FFmpeg),
- and the TWEWY layer: `runtime/hle/twewy.c` (the gamepad controls: battles, scan, menus, Pins, shops, minigames)
  and `tools/patches.py` (43 places in the game's code where the generated C calls into the runtime instead).

### Where it comes from

This is a fork of [bros35](https://github.com/gminustwo/bros35) (MIT), a recompilation of *Super Mario Bros. 35*,
which itself comes from the PrimeRecomp / LAS Recomp line of Switch recompilations. The recompiler, the operating
system stand-in and the renderer are theirs, extended here; the TWEWY layer, its patches and many runtime and renderer
fixes are this fork's. What served only those other games is gone (their online play and server, their hooks,
settings and data, the start screen, the Windows / macOS / Android builds). The program, its game library, its
settings file and its log still carry the upstream name: `bros35`, `bros35game.so`, `bros35.ini`, `bros35.log`.

## Status

- **Tested on Linux x86-64** (Batocera, AMD Radeon, Vulkan): 1080p at 60 fps. The story has been played through Week 1
  and into Week 2 with the gamepad controls; later parts of the game are not verified yet.
- Linux only (x86-64 tested; an aarch64 build is set up in the Makefile but untried).
- The renderer needs four settings for TWEWY (without them, sprites can be drawn from stale data: whole sprite sheets
  as grids, characters swapped). The installed `twewy-recomp` command sets them; they aren't the program's defaults yet.

## Controls (gamepad)

| Where | Controls |
|---|---|
| Everywhere | Left stick moves Neku. |
| Battle | X, Y, B, A, L1, R1 = your pins from left to right (each button only its own pin; held = keeps using it). ZL = your partner's pin, R3 = sync special, ZR = next target. On Beat's turn Neku keeps the left stick and his pins; ZL sends Beat at a foe, the right stick steers him. |
| Field | A talks / examines. Y = your partner when a bubble is up, otherwise the mission mail. X = scan: L/R or the d-pad pick a thought or Noise, A reads it or starts the battle (to chain more Noise into it, move the box onto another Noise and press A again). START = phone menu. |
| Menus | The d-pad moves the yellow box, A selects, B backs out; the right stick scrolls lists. |
| Pins | A picks a pin up, the d-pad carries it, A puts it down on a deck slot, or on the bin (top right) to sell it. |
| Tin Pin Slammer | Left stick aims your pin, let go to launch; d-pad up / right / down = the three specials. |

More detail: [docs/controls.md](docs/controls.md).

## What you need

- **Your own game files:** *The World Ends with You -Final Remix-* for Nintendo Switch, **version 1.0.0** (title ID
  0100C1500B82E000): the `exefs` folder (`main`, `main.npdm`, `sdk`, `subsdk0`) and the `romfs` folder, extracted from
  your own dump with your usual Switch tools (in Ryujinx: right-click the game, Extract Data -> ExeFS, then RomFS).
  Any copy of v1.0.0 works; nothing here is tied to one person's dump. This project never asks for or uses console
  keys.
- **A Linux PC:** 64-bit x86, a CPU with AVX2 (most from 2013 on; older ones: the `x86-64-v2` build below), a GPU
  with a Vulkan 1.3 driver (Mesa's RADV or ANV, or NVIDIA's driver; tested: AMD Radeon on RADV), and about 8 GB free
  for the game files and the build.
- **git**, and **podman or docker**: the build runs in a container (Ubuntu 22.04, `tools/linux/Containerfile`), so
  nothing else needs installing on your system, and the result runs on any distribution with glibc 2.35 or newer.
- A controller is recommended (anything SDL knows: Xbox, PlayStation, Switch Pro, 8BitDo...); keyboard works too.

How your files are checked, without anything of the game in this repository: each of the 43 patch places is checked
against a SHA-256 hash of the game code it was written for (`tools/patches.py`), so another version of the game stops
the build with a message instead of building wrong code; your `romfs` folder is checked against a list of **hashes**
of the game's file paths and their sizes (`runtime/romfs_files.h`), so missing or cut-short files are reported. What
the repository does contain about the game is what any patch or mod needs to find its way around: addresses in the
game's code, offsets into its objects, and the names of the game's classes and methods those belong to.

## Installing on Linux

**1. Get the code, and put your game files in it:**

    git clone https://github.com/kforbus3/twewy-recomp.git
    cd twewy-recomp
    mkdir -p extracted
    cp -r /path/to/your/exefs extracted/exefs
    cp -r /path/to/your/romfs extracted/romfs

(`extracted/` is ignored by git: never commit it, or attach any of it to an issue.)

**2. Build:**

    tools/linux/build.sh

On a CPU without AVX2: `tools/linux/build.sh x86-64-v2`. The first build takes a while: the container image (a few
minutes), the libraries it links against - SDL 3, FFmpeg, shaderc - built from pinned sources (20-40 minutes, once),
then the game code: generated from your `exefs` (about 5 minutes) and compiled (10-30 minutes). Later builds reuse
what's there. If your game files aren't v1.0.0 the build stops and says so.

**3. Install:**

    tools/linux/install.sh

This puts the game in `~/.local/share/twewy-recomp` (or the folder you give it): `app/` (the program, the game code
library, its libraries and fonts) and `data/` (your game files - hard-linked from the checkout where possible, else
copied - then your saves, settings and log). It also adds the command `twewy-recomp` (in `~/.local/bin`) and an
entry in your desktop's applications menu.

**4. Play:**

    twewy-recomp

or start *TWEWY Recomp* from the applications menu. The game starts straight away; if your files aren't ready it says
what's missing and stops. Controls: [docs/controls.md](docs/controls.md). The settings menu (video, sound, controls and
rebinding, language) opens with F1, or with both sticks pressed in.

**Your saves, settings and log** are in `~/.local/share/twewy-recomp/data`: `save/`, `bros35.ini` and `bros35.log` (the
log is replaced at every start - the one before is `bros35.previous.log`; attach it to bug reports).

**Updating:** `git pull`, then `tools/linux/build.sh` and `tools/linux/install.sh` again. Saves and settings in `data/`
are kept.

**Uninstalling:** back up `~/.local/share/twewy-recomp/data/save` if you want your saves, then
`rm -rf ~/.local/share/twewy-recomp ~/.local/bin/twewy-recomp ~/.local/share/applications/twewy-recomp.desktop`.

### Running from the checkout, and building by hand

`build/bros35` runs straight from the checkout: its `extracted/` makes the checkout the data folder. Set the renderer
settings the installed command sets for you (without them, sprites can be drawn from stale data in this game):

    LARECOMP_VK_VCACHE=0 LARECOMP_TEX_FULLHASH=1 LARECOMP_VK_NO_TEX_MEMO=1 LARECOMP_VK_TEX_WATCH=0 build/bros35

`--data-root=<folder>` uses another data folder (it holds `extracted/exefs` and `extracted/romfs`); `--help` lists the
options. What `tools/linux/build.sh` runs inside the container, for building by other means:

1. The generator's Python environment, once: `python3.12 -m venv tools/venv && tools/venv/bin/pip install lz4 capstone
   unicorn` (any Python 3.10+ with venv outside the container).
2. The libraries, once: `tools/linux/build_deps.sh x86_64` (into `build/linux/x86_64/deps`).
3. The game code from your files: `make gen ARCH=x86_64`.
4. The program and the game code library:
   `make -j ARCH=x86_64 B=build GENARCH=-march=x86-64-v3 DEPS=$PWD/build/linux/x86_64/deps SHADERC=-lshaderc_shared`
   -> `build/bros35` and `build/bros35game.so` (GENARCH=-march=x86-64-v2 for a CPU without AVX2).

## Legal

This is a fan project. It is not affiliated with, endorsed by or sponsored by Square Enix or Nintendo. *The World Ends
with You* is a trademark of Square Enix; Nintendo Switch is a trademark of Nintendo. No game files, game code, assets
or fonts of the game are included in this repository. You must provide your own legally obtained copy of the game.

## License

The code is open source under the [MIT License](LICENSE), with the copyright notices of the projects it comes from.
The third-party components in `third_party/` keep their own licenses. The license covers this project's code only,
nothing of the game, which you must supply yourself.
