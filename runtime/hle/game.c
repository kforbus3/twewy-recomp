// What the runtime asks about the running game: its frame rate and the presentation pace, whether it is "in play",
// and the hooks installed at each boot (TWEWY's: runtime/hle/twewy.c).
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>

#include "../hle.h"
#include "../kernel.h"
#include "../platform.h"
#include "../settings.h"

int g_start_screen;  // (0: there is no start screen - kept for the renderer's checks)

// Current area, for the logs ("-": not known)
const char *game_level_name(void) { return "-"; }

// Frame rate: the frames presented per second. TWEWY runs one step of its own per presented frame: 60.
int game_frame_rate(void) { return 60; }

// The simulation's figures for the FPS overlay and the stats line (runtime/nvn/vulkan/exec.c): TWEWY's update loop has
// no hook here, so they stay 0 (the overlay's render and GPU times are measured by the renderer itself).
uint64_t game_ticks_total(void) { return 0; }
uint64_t game_sim_ns(void) { return 0; }
uint64_t game_update_busy_ns(void) { return 0; }

// The Switch presents at the display's vsync times the window's present interval (1 here) and blocks until then;
// the host waits for the frame's deadline the same way (runtime/nvn/objects.c nvnQueuePresentTexture). A frame
// later than a few periods starts the schedule over instead of rushing to catch up.
void game_pace_present(int interval) {
    static int once;
    if (!once++) {
        extern KThread *kernel_current_thread(void);
        KThread *t = kernel_current_thread();
        LOG("[pace] frames presented by thread %x\n", t ? t->handle : 0);
    }
    int fps = game_frame_rate();
    static uint64_t next;
    uint64_t period = (uint64_t)(1e9 * (interval > 0 ? interval : 1) / fps), now = plat_now_ns();
    if (!next || now > next + 4 * period) next = now;
    else plat_sleep_until_ns(next);
    uint64_t presented = plat_now_ns();
    // (idle, not work: the frame pacing's busy time - runtime/nvn/vulkan/exec.c vk_pace_frame - leaves it out)
    extern __thread uint64_t g_blocked_ns;
    g_blocked_ns += presented - now;
    next += period;
}

// "In play": the runtime's input layer gives the face buttons their play bindings then, and their menu meaning
// otherwise (runtime/hle/input.c). TWEWY's controls are its own layer (runtime/hle/twewy.c), which wants the menu
// meaning everywhere: never in play.
bool game_in_play(void) { return false; }
// (runtime/kernel.c's short-stall report is for stalls in play: none)
bool game_played_recently(uint64_t frames) {
    (void)frames;
    return false;
}

void game_hooks_init(void) {  // (each boot, after dispatch_init)
    extern void twewy_hooks_init(void);
    twewy_hooks_init();
}
