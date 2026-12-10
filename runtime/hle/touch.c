// nn::hid touch screen, served by the host (TWEWY -Final Remix-: handheld play is touch play). The game reads
// "virtual fingers" set by the gamepad layer (touch_set: runtime/hle/twewy.c) or a test script:
// LARECOMP_TOUCH="frame:x/y:frames,frame:x1/y1>x2/y2:frames,..." - a tap held `frames` presents, or a drag from
// (x1,y1) to (x2,y2) over `frames`; coordinates in the 1280x720 touch screen.
// TouchScreenState<N>: int64 samplingNumber, int32 count, int32 reserved, TouchState[N] (40 bytes: int64 deltaTime,
// uint32 attributes (1 start, 2 end), int32 fingerId, int32 x, y, diameterX, diameterY, rotationAngle, reserved).
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include "../hle.h"
#include "touch.h"

static pthread_mutex_t g_touch_lock = PTHREAD_MUTEX_INITIALIZER;
static TouchPoint g_points[TOUCH_MAX];
static int g_npoints;
static int64_t g_sampling;
static int g_prev_ids[TOUCH_MAX], g_nprev;

void touch_set(int n, const TouchPoint *pts) {
    if (n > TOUCH_MAX) n = TOUCH_MAX;
    pthread_mutex_lock(&g_touch_lock);
    g_npoints = n < 0 ? 0 : n;
    if (g_npoints) memcpy(g_points, pts, g_npoints * sizeof *pts);
    pthread_mutex_unlock(&g_touch_lock);
}

// ---- LARECOMP_TOUCH test script, stepped once per game frame (the presents counter)
typedef struct { long at, frames; int x1, y1, x2, y2; } TouchStep;
static TouchStep g_script[64];
static int g_nscript = -1;
static void script_load(void) {
    g_nscript = 0;
    const char *e = getenv("LARECOMP_TOUCH");
    for (const char *p = e; p && *p && g_nscript < 64;) {
        TouchStep s = {0};
        s.at = strtol(p, (char **)&p, 10);
        if (*p++ != ':') break;
        s.x1 = s.x2 = (int)strtol(p, (char **)&p, 10);
        if (*p++ != '/') break;
        s.y1 = s.y2 = (int)strtol(p, (char **)&p, 10);
        if (*p == '>') { p++; s.x2 = (int)strtol(p, (char **)&p, 10); if (*p++ != '/') break; s.y2 = (int)strtol(p, (char **)&p, 10); }
        if (*p++ != ':') break;
        s.frames = strtol(p, (char **)&p, 10);
        g_script[g_nscript++] = s;
        while (*p == ',') p++;
    }
    if (g_nscript) LOG("[touch] script: %d steps\n", g_nscript);
}
static void script_step(void) {
    if (g_nscript < 0) script_load();
    if (!g_nscript) return;
    extern uint64_t renderer_present_count(void);
    long f = (long)renderer_present_count();
    for (int i = 0; i < g_nscript; i++) {
        TouchStep *s = &g_script[i];
        if (f >= s->at && f < s->at + s->frames) {
            float t = s->frames > 1 ? (float)(f - s->at) / (float)(s->frames - 1) : 1.0f;
            TouchPoint p = {(int)(s->x1 + (s->x2 - s->x1) * t), (int)(s->y1 + (s->y2 - s->y1) * t), 0};
            touch_set(1, &p);
            return;
        }
        if (f == s->at + s->frames) { touch_set(0, NULL); return; }
    }
}

static void fill_state(uint8_t *out, int cap) {
    script_step();
    pthread_mutex_lock(&g_touch_lock);
    int n = g_npoints < cap ? g_npoints : cap;
    memset(out, 0, 16 + (size_t)cap * 40);
    *(int64_t *)out = ++g_sampling;
    *(int32_t *)(out + 8) = n;
    for (int i = 0; i < n; i++) {
        uint8_t *t = out + 16 + i * 40;
        bool was = false;
        for (int j = 0; j < g_nprev; j++) was |= g_prev_ids[j] == g_points[i].id;
        *(uint32_t *)(t + 8) = was ? 0 : 1;  // TouchAttribute Start on its first sample
        *(int32_t *)(t + 12) = g_points[i].id;
        *(int32_t *)(t + 16) = g_points[i].x;
        *(int32_t *)(t + 20) = g_points[i].y;
        *(int32_t *)(t + 24) = 15;
        *(int32_t *)(t + 28) = 15;
    }
    g_nprev = n;
    for (int i = 0; i < n; i++) g_prev_ids[i] = g_points[i].id;
    pthread_mutex_unlock(&g_touch_lock);
}

// GetTouchScreenState<N>(TouchScreenState<N>*): the latest state
#define TS_ONE(N) \
    HLE_FUNC("_ZN2nn3hid19GetTouchScreenStateILm" #N "EEEvPNS0_16TouchScreenStateIXT_EEE", touch_state_##N) { \
        fill_state((uint8_t *)(uintptr_t)c->x[0], N); }
// GetTouchScreenStates<N>(TouchScreenState<N>*, int count) -> int written: newest first; we give the one latest
#define TS_MANY(N) \
    HLE_FUNC("_ZN2nn3hid20GetTouchScreenStatesILm" #N "EEEiPNS0_16TouchScreenStateIXT_EEEi", touch_states_##N) { \
        if ((int)c->x[1] < 1) { c->x[0] = 0; return; } \
        fill_state((uint8_t *)(uintptr_t)c->x[0], N); c->x[0] = 1; }
// (one per line: HLE_FUNC names its registration after the line)
TS_ONE(1)
TS_MANY(1)
TS_ONE(2)
TS_MANY(2)
TS_ONE(3)
TS_MANY(3)
TS_ONE(4)
TS_MANY(4)
TS_ONE(5)
TS_MANY(5)
TS_ONE(6)
TS_MANY(6)
TS_ONE(7)
TS_MANY(7)
TS_ONE(8)
TS_MANY(8)
TS_ONE(9)
TS_MANY(9)
TS_ONE(10)
TS_MANY(10)
TS_ONE(11)
TS_MANY(11)
TS_ONE(12)
TS_MANY(12)
TS_ONE(13)
TS_MANY(13)
TS_ONE(14)
TS_MANY(14)
TS_ONE(15)
TS_MANY(15)
TS_ONE(16)
TS_MANY(16)
HLE_FUNC("_ZN2nn3hid21InitializeTouchScreenEv", touch_initialize) { (void)c; LOG("[touch] touch screen initialized\n"); }

// (debug) the touch now set: 1 + its first point, or 0 (twewy.c's battle log)
int touch_debug_last(int *x, int *y) {
    if (g_npoints <= 0) return 0;
    *x = g_points[0].x, *y = g_points[0].y;
    return 1;
}
