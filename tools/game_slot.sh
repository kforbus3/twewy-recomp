# Sourced by the test scripts before they start ./build/bros35: a new test copy of the game starts only while the
# machine has at least 10 GB free (each copy takes ~2 GB; too many at once ran it out of memory). Launches are taken one
# at a time and the next waits ~20 s, so the copy just started has grown before memory is measured again.
# LARECOMP_MIN_FREE_GB (default 10), LARECOMP_SLOT_DIR.
GAME_MIN_FREE_GB=${LARECOMP_MIN_FREE_GB:-10}
GAME_SLOT_DIR=${LARECOMP_SLOT_DIR:-$HOME/.cache/bros35_test_slots}
mkdir -p "$GAME_SLOT_DIR"
game_free_gb() {  # MemAvailable: what Linux can hand out without swapping
    awk '/^MemAvailable:/ {printf "%d", $2 / 1048576}' /proc/meminfo
}
L="$GAME_SLOT_DIR/launch"
until mkdir "$L" 2>/dev/null; do
    if ! kill -0 "$(cat "$L/pid" 2>/dev/null)" 2>/dev/null && [ -n "$(find "$L" -maxdepth 0 -mmin +2 2>/dev/null)" ]; then
        rm -rf "$L"  # (stale: holder gone for 2+ minutes)
    fi
    sleep 2
done
echo $$ > "$L/pid"
until [ "$(game_free_gb)" -ge "$GAME_MIN_FREE_GB" ]; do sleep 5; done
( sleep 20; rm -rf "$L" ) >/dev/null 2>&1 &
GAME_SLOT=  # (nothing to release at exit)
# test runs never write the player's bros35.ini: a scratch copy unless the caller gave LARECOMP_SETTINGS
if [ -z "$LARECOMP_SETTINGS" ]; then
    mkdir -p build/test_ini
    LARECOMP_SETTINGS="build/test_ini/settings_$$.ini"
    cp bros35.ini "$LARECOMP_SETTINGS" 2>/dev/null || : > "$LARECOMP_SETTINGS"
    export LARECOMP_SETTINGS
fi
