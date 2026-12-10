#!/bin/bash
# tools/linux/build.sh [x86-64-v3 | x86-64-v2]: the whole build, inside the build container (podman or docker):
#   the container image (tools/linux/Containerfile, once), the libraries (tools/linux/build_deps.sh, once), the game
#   code generator's Python environment (tools/venv, once), the game code from your own game files (make gen), then
#   the program and the game code library (make) -> build/bros35, build/bros35game.so.
# x86-64-v3 (the default) needs a CPU with AVX2 and FMA (most from 2013 on); x86-64-v2 runs on older ones, slower.
# Needs podman or docker, and your game files in extracted/exefs and extracted/romfs (README.md).
set -euo pipefail
cd "$(dirname "$0")/../.."
LEVEL=${1:-x86-64-v3}
case "$LEVEL" in x86-64-v3 | x86-64-v2) ;; *) echo "usage: $0 [x86-64-v3 | x86-64-v2]" >&2; exit 2 ;; esac
if [ ! -f extracted/exefs/main ] || [ ! -d extracted/romfs ]; then
    echo "Put your own game files in extracted/exefs and extracted/romfs first (README.md)." >&2
    exit 1
fi
ENGINE=$(command -v podman || command -v docker || true)
[ -n "$ENGINE" ] || { echo "Needs podman or docker (README.md)." >&2; exit 1; }
IMAGE=${TWEWY_BUILD_IMAGE:-twewy-recomp-build}
if ! "$ENGINE" image inspect "$IMAGE" >/dev/null 2>&1; then
    echo "== the build container image (once; a few minutes)"
    "$ENGINE" build -t "$IMAGE" -f tools/linux/Containerfile tools/linux  # (context: that folder only - not your game files)
fi
RUN=(--rm -e HOME=/tmp -v "$PWD:/src:Z" -w /src)
case "$(basename "$ENGINE")" in
    docker) RUN+=(-u "$(id -u):$(id -g)") ;;   # (files the build writes stay yours)
    podman) RUN+=(--userns=keep-id) ;;
esac
"$ENGINE" run "${RUN[@]}" "$IMAGE" bash -c '
set -e
if [ ! -x tools/venv/bin/python ]; then
    echo "== the generator'"'"'s Python environment (once)"
    python3.12 -m venv tools/venv && tools/venv/bin/pip install -q lz4 capstone unicorn
fi
if [ ! -e build/linux/x86_64/deps/lib/libSDL3.so ]; then
    echo "== the libraries: SDL 3, FFmpeg, shaderc (once; downloads their sources, 20-40 minutes)"
    tools/linux/build_deps.sh x86_64
fi
echo "== the game code, from your game files (about 5 minutes)"
make gen ARCH=x86_64
echo "== the program and the game code library (10-30 minutes)"
make -j"$(nproc)" ARCH=x86_64 B=build GENARCH=-march='"$LEVEL"' DEPS=/src/build/linux/x86_64/deps SHADERC=-lshaderc_shared
'
echo "Built: build/bros35 and build/bros35game.so. Next: tools/linux/install.sh (README.md)."
