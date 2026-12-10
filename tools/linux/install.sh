#!/bin/bash
# tools/linux/install.sh [folder]: installs the built game (tools/linux/build.sh) for this user, in one folder
# (default ~/.local/share/twewy-recomp):
#   <folder>/app    the program, the game code library, the libraries it was built with (app/lib: SDL 3, FFmpeg,
#                   shaderc - the Vulkan loader and the GPU driver are the system's) and the menu's fonts
#   <folder>/data   your game files (data/extracted: hard links to the checkout's where the file system allows, else a
#                   copy), then the saves, settings and the log
# plus the command ~/.local/bin/twewy-recomp and an entry in the desktop's applications menu. Run it again after a
# new build: the app is replaced, data/ (saves, settings) is kept.
set -euo pipefail
cd "$(dirname "$0")/../.."
DEST=${1:-$HOME/.local/share/twewy-recomp}
DEST=$(mkdir -p "$DEST" && cd "$DEST" && pwd)
for f in build/bros35 build/bros35game.so build/bros35game.so.id; do
    [ -e "$f" ] || { echo "Build first: tools/linux/build.sh (README.md) - $f is missing." >&2; exit 1; }
done
rm -rf "$DEST/app"
mkdir -p "$DEST/app/lib" "$DEST/data"
cp build/bros35 build/bros35game.so build/bros35game.so.id "$DEST/app/"
cp -P build/linux/x86_64/deps/lib/*.so* "$DEST/app/lib/"
cp third_party/fonts/Rubik/Rubik-SemiBold.ttf third_party/fonts/PressStart2P/PressStart2P-Regular.ttf "$DEST/app/"
cp third_party/fonts/Rubik/OFL.txt "$DEST/app/Rubik-OFL.txt"
cp third_party/fonts/PressStart2P/OFL.txt "$DEST/app/PressStart2P-OFL.txt"
cp LICENSE README.md "$DEST/app/"
if [ ! -d "$DEST/data/extracted/exefs" ]; then
    echo "== your game files -> $DEST/data/extracted"
    rm -rf "$DEST/data/extracted"
    cp -al extracted "$DEST/data/extracted" 2>/dev/null || { rm -rf "$DEST/data/extracted"; cp -a extracted "$DEST/data/extracted"; }
fi
mkdir -p "$HOME/.local/bin"
cat > "$HOME/.local/bin/twewy-recomp" <<EOF
#!/bin/sh
# TWEWY Recomp (tools/linux/install.sh). The renderer settings below avoid sprites drawn from stale data in this game.
export LARECOMP_VK_VCACHE=\${LARECOMP_VK_VCACHE:-0} LARECOMP_TEX_FULLHASH=\${LARECOMP_TEX_FULLHASH:-1}
export LARECOMP_VK_NO_TEX_MEMO=\${LARECOMP_VK_NO_TEX_MEMO:-1} LARECOMP_VK_TEX_WATCH=\${LARECOMP_VK_TEX_WATCH:-0}
exec "$DEST/app/bros35" --data-root="$DEST/data" "\$@"
EOF
chmod +x "$HOME/.local/bin/twewy-recomp"
mkdir -p "$HOME/.local/share/applications"
cat > "$HOME/.local/share/applications/twewy-recomp.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=TWEWY Recomp
Comment=The World Ends with You -Final Remix-, from your own game files
Exec=$HOME/.local/bin/twewy-recomp
Terminal=false
Categories=Game;
EOF
echo "Installed in $DEST. Start it with: twewy-recomp (or from the applications menu)."
case ":$PATH:" in *":$HOME/.local/bin:"*) ;; *) echo "(~/.local/bin isn't on your PATH: run $HOME/.local/bin/twewy-recomp)" ;; esac
