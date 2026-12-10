// Controller input: SDL keyboard / mouse / gamepad -> nn::hid Npad state.
//
// All go through the player's bindings (runtime/hle/bindings.c, defaults there: keyboard and mouse as a PC shooter,
// WASD, the mouse aiming (runtime/hle/game.c mouse aim), clicks to shoot and lock on; controller by position,
// Switch A = east) - except in the game's menus, where the keyboard's menu keys (Space / Left Alt by default) and the
// controller's face buttons by their labels confirm and go back (menu keys, menu face buttons below).
#include <SDL3/SDL.h>
#include <ctype.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../hle.h"
#include "../nvn/nvn.h"
#include "../nvn/renderer.h"
#include "../settings.h"
#include "../input_bind.h"

// runtime/hle/motion.c
void motion_init(bool deck);
void motion_pad(SDL_Gamepad *pad);
void motion_event(const SDL_Event *e);
void motion_frame(uint64_t frame);

enum {
    BTN_A = 0, BTN_B, BTN_X, BTN_Y, BTN_LSTICK, BTN_RSTICK, BTN_L, BTN_R, BTN_ZL, BTN_ZR, BTN_PLUS, BTN_MINUS,
    BTN_LEFT, BTN_UP, BTN_RIGHT, BTN_DOWN
};

_Static_assert(BTN_DOWN == BIND_DOWN && BTN_ZL == BIND_ZL, "bindings follow the button bits");

static _Atomic uint64_t key_buttons, pad_buttons;
static _Atomic int32_t key_lx, key_ly, key_rx, key_ry, pad_lx, pad_ly, pad_rx, pad_ry;
static uint8_t keys_down[BIND_KEY_HOST_COUNT];  // keys, then mouse buttons and the wheel (BIND_MOUSE_*)
static SDL_Gamepad *pad;  // the controller played with: see use_pad
static _Atomic int64_t sampling;

// Host keys / buttons held by a test script (LARECOMP_HOST_INPUT, input_frame): they go through the bindings
static uint8_t test_keys[BIND_KEY_HOST_COUNT];
static _Atomic uint32_t test_pad;
static _Atomic int32_t test_lx, test_ly, test_rx, test_ry;  // (a resting stick's drift: "lstick" / "rstick" in LARECOMP_HOST_INPUT)
static bool host_test;  // (then a real controller is left out: the player's own pad must not spoil the test)

static int held_key(int sc) { return sc > 0 && sc < BIND_KEY_HOST_COUNT && (keys_down[sc] || test_keys[sc]); }

// Menu keys: a key pressed while the game isn't in play (its menus, the map, the title screen, cutscenes;
// game_in_play) means what it would in a PC game's menus - the keyboard's Menus: accept / back bindings (Space and
// Left Alt by default; Enter and Esc / Backspace too, not shown) confirm (A) and go back (B), Q / E switch the pause
// menu's pages (L / R), the arrows move (d-pad), Delete is Minus (the save slots' Erase, the pause screen's Exit: Esc,
// Minus in play, is Back there, so nothing pressed Minus in menus and its prompts kept the Switch's icon) - instead of
// its binding. A key keeps the meaning it was pressed with until it's let go (Esc opening the pause menu isn't also
// its Back). A modifier as back (Left Alt) is a B press as it's let go by itself (back_on_release).
extern bool game_in_play(void);  // runtime/hle/game.c
static uint8_t key_menu[BIND_KEY_HOST_COUNT];
static bool modifier_key(int sc) { return sc >= SDL_SCANCODE_LCTRL && sc <= SDL_SCANCODE_RGUI; }
static bool back_on_release(int sc) { return sc > 0 && sc == g_bind_key[BIND_MENU_BACK] && modifier_key(sc); }
static int menu_key(int sc) {
    if (sc > 0 && sc == g_bind_key[BIND_MENU_ACCEPT]) return BTN_A;
    if (sc > 0 && sc == g_bind_key[BIND_MENU_BACK]) return BTN_B;
    switch (sc) {
    case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: return BTN_A;
    case SDL_SCANCODE_ESCAPE: case SDL_SCANCODE_BACKSPACE: return BTN_B;
    case SDL_SCANCODE_DELETE: return BTN_MINUS;
    case SDL_SCANCODE_Q: return BTN_L;
    case SDL_SCANCODE_E: return BTN_R;
    case SDL_SCANCODE_UP: return BTN_UP;
    case SDL_SCANCODE_DOWN: return BTN_DOWN;
    case SDL_SCANCODE_LEFT: return BTN_LEFT;
    case SDL_SCANCODE_RIGHT: return BTN_RIGHT;
    default: return -1;
    }
}
// (a left-hand modifier bound stands for either side's: Shift runs with either)
static int bound_held1(int sc) { return held_key(sc) && !(key_menu[sc] && menu_key(sc) >= 0); }
static int bound_held(int sc) {
    return bound_held1(sc) || (sc >= SDL_SCANCODE_LCTRL && sc <= SDL_SCANCODE_LGUI && bound_held1(sc + 4));
}

// Through the bindings (runtime/hle/bindings.c: g_bind_key), read on every key event, so a rebind applies at once.
// A binding is on while all its keys are held (a combo: E + 1). A combo on makes its keys its own until each is let
// go: a binding of fewer of them stays off - E + 1 doesn't also press what 1 is bound to, nor does letting
// go of E first (issue #30). (A key bound by itself and also held for a combo, E, is pressed as the combo starts.)
static uint8_t key_combo[BIND_KEY_HOST_COUNT];  // per key: the most keys of a combo on that it's part of
static bool key_on[BIND_KEY_COUNT];
static void recompute_keyboard(void) {
    int k[BIND_KEY_COUNT][BIND_COMBO], n[BIND_KEY_COUNT];
    for (int sc = 1; sc < BIND_KEY_HOST_COUNT; sc++)
        if (!held_key(sc)) key_combo[sc] = 0;
    for (int i = 0; i < BIND_PLAY_KEY_COUNT; i++) {  // (the menu keys aren't bindings in play)
        n[i] = bind_key_combo(i, k[i]);
        bool on = n[i] > 0;
        for (int j = 0; j < n[i] && on; j++) on = bound_held(k[i][j]);
        key_on[i] = on;
        for (int j = 0; j < n[i] && on && n[i] > 1; j++)
            if (key_combo[k[i][j]] < n[i]) key_combo[k[i][j]] = (uint8_t)n[i];
    }
    for (int i = 0; i < BIND_PLAY_KEY_COUNT; i++)
        for (int j = 0; j < n[i] && key_on[i]; j++) key_on[i] = key_combo[k[i][j]] <= n[i];
    static int log_keys = -1;
    if (log_keys < 0) log_keys = getenv("LARECOMP_LOG_KEYS") != NULL;
    if (log_keys) {  // (test) the inputs on, as they change
        static char last[256];
        char now[256] = "";
        for (int i = 0; i < BIND_PLAY_KEY_COUNT; i++)
            if (key_on[i]) snprintf(now + strlen(now), sizeof now - strlen(now), " %s", bind_input_name(i));
        if (strcmp(now, last)) { LOG("[input] keys on:%s\n", now[0] ? now : " (none)"); snprintf(last, sizeof last, "%s", now); }
    }
    uint64_t b = 0;
    for (int i = 0; i < BIND_PAD_COUNT; i++)
        if (key_on[i]) b |= 1ull << i;
    for (int sc = 1; sc < BIND_KEY_HOST_COUNT; sc++)
        if (key_menu[sc] && held_key(sc) && menu_key(sc) >= 0 && !back_on_release(sc)) b |= 1ull << menu_key(sc);
    key_buttons = b;
    key_lx = (key_on[BIND_LS_RIGHT] - key_on[BIND_LS_LEFT]) * 32767;
    key_ly = (key_on[BIND_LS_UP] - key_on[BIND_LS_DOWN]) * 32767;
    key_rx = (key_on[BIND_RS_RIGHT] - key_on[BIND_RS_LEFT]) * 32767;
    key_ry = (key_on[BIND_RS_UP] - key_on[BIND_RS_DOWN]) * 32767;
}

// ---- Mouse (runtime/hle/game.c mouse aim)
// Captured - relative mode: no cursor, raw motion - while the game is in play, its window has focus, no overlay menu is
// up and Mouse aim is on; released otherwise (in the game's menus the cursor comes back). Its motion is summed here
// and taken once per gameplay frame (input_mouse_take). Its buttons and wheel are bindings (BIND_MOUSE_*), taken
// while in play; a wheel notch holds its binding for a few frames.
static _Atomic int64_t mouse_dx, mouse_dy;  // counts, x256
static _Atomic int32_t mouse_rx, mouse_ry;  // the right stick, when the motion can't aim directly (game.c)
static bool mouse_captured;
static int wheel_frames[2];

bool input_mouse_take(float *dx, float *dy) {
    int64_t x = atomic_exchange(&mouse_dx, 0), y = atomic_exchange(&mouse_dy, 0);
    *dx = x / 256.0f, *dy = y / 256.0f;
    return x || y;
}
void input_mouse_stick(int32_t rx, int32_t ry) { mouse_rx = rx, mouse_ry = ry; }

// The pointer, while the mouse isn't captured (the game's menus and cutscenes, Mouse aim off): hidden, and shown again
// as soon as the mouse moves a little or clicks,
// - once a controller is what's played with: it sat in the middle of the screen while playing with
//   a controller (issue #51);
// - after 10 s without moving.
// Motion right after the capture changes is left out (SDL may move the pointer back then).
static _Atomic bool pad_in_use;  // a controller used since the mouse last moved
static _Atomic bool pointer_away;  // hidden until the mouse moves: let go by the game, or still for 10 s
static float pointer_moved;      // (pixels the mouse moved since it was hidden)
static uint64_t capture_changed_ns, pointer_used_ns;

static bool scripted_run(void);
void input_mouse_frame(SDL_Window *w) {  // (the event loop, each pass)
    bool want = false;  // (the mouse is never captured: no mouse aim)
    uint64_t now = SDL_GetTicksNS();
    if (!pointer_used_ns) pointer_used_ns = now;
    if (!mouse_captured && !pointer_away && now - pointer_used_ns > 10000000000ull) pointer_away = true;
    bool hide = pad_in_use || pointer_away;
    if (hide == SDL_CursorVisible()) {  // (checked each pass)
        if (hide) SDL_HideCursor(), pointer_moved = 0;
        else SDL_ShowCursor();
        static int n;
        if (n < 20)
            LOG("[input] pointer %s%s\n", !hide ? "shown" : pad_in_use ? "hidden: a controller is in use"
                                                   : now - pointer_used_ns > 10000000000ull ? "hidden: still for 10 s"
                                                   : "hidden: the game let the mouse go",
                ++n == 20 ? " (no more of these)" : "");
    }
    if (want == mouse_captured) return;
    SDL_SetWindowRelativeMouseMode(w, want);
    mouse_captured = want;
    mouse_dx = mouse_dy = 0;
    capture_changed_ns = now;
    if (!want) pointer_away = true;  // (until the mouse moves: not over a cutscene)
    LOG("[input] mouse %s\n", want ? "captured (mouse aim)" : "released");
}

// A modifier bound to Menus: back, let go by itself (back_on_release): a B press, held for a few of the game's reads
static _Atomic int64_t menu_b_from, menu_b_to;
static bool back_pending;  // (it's held, and nothing else was pressed since)
// The keyboard or mouse was used last, not a controller (runtime/hle/rumble.c: no rumble then)
static _Atomic bool keys_last;
bool input_keys_last(void) { return keys_last; }

static void pointer_used(float dx, float dy, bool click) {
    uint64_t now = SDL_GetTicksNS();
    if (!click && now - capture_changed_ns < 200000000ull) return;
    pointer_used_ns = now;
    if (!pad_in_use && !pointer_away) return;
    pointer_moved += fabsf(dx) + fabsf(dy);
    if (click || pointer_moved > 12) pad_in_use = pointer_away = false;
}
static void pad_used(void) { pad_in_use = true; }

// Every event, before the overlay menu takes its own (runtime/nvn/vulkan/device.c ui_run): what's being played with
void input_pointer_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_MOUSE_MOTION: pointer_used(e->motion.xrel, e->motion.yrel, false); break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: pointer_used(0, 0, true); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: pad_used(); break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: if (abs(e->gaxis.value) > 20000) pad_used(); break;
    default: break;
    }
}

// A stick's dead zone (Controls tab; issue #14): the game's own is small - about 5% of full tilt - and it acts hard
// just past it (measured: the right stick resting at 7.6% turned the view a full circle in 5 s; the left at 6.1% walked
// slowly), so a stick resting a little off its middle moved the player character. Radial: within dz of the
// middle it reads 0; past it the tilt is scaled back up from 0, so no step at its edge and full tilt stays full (with
// the game's own on top, 5% here ignores sticks resting up to ~10% off).
static void dead_zone(_Atomic int32_t *xa, _Atomic int32_t *ya, int32_t x, int32_t y, float dz) {
    float fx = x / 32767.0f, fy = y / 32767.0f, m = sqrtf(fx * fx + fy * fy);
    if (dz > 0 && m <= dz) x = y = 0;
    else if (dz > 0) {
        float k = (m - dz) / (1 - dz) / m;
        x = (int32_t)lroundf(fminf(fmaxf(fx * k, -1), 1) * 32767), y = (int32_t)lroundf(fminf(fmaxf(fy * k, -1), 1) * 32767);
    }
    *xa = x, *ya = y;
}

// The left stick's straight ahead (Controls tab; issue #59): within straight_deg of straight up or down it reads
// straight, its full tilt kept. A stick in a round gate is
// rarely pushed dead straight (a GameCube stick's gate has notches there), so walking went in curves.
static void straight_snap(_Atomic int32_t *xa, _Atomic int32_t *ya) {
    int32_t x = *xa, y = *ya;
    if (g_settings.straight_deg <= 0 || !x || !y) return;
    if (fabsf((float)x) > fabsf((float)y) * tanf((float)g_settings.straight_deg * 3.14159265f / 180)) return;
    float m = fminf(sqrtf((float)x * x + (float)y * y), 32767);
    *xa = 0, *ya = (int32_t)lroundf(y < 0 ? -m : m);
}

// The controller's sticks as they are (the Controls tab's dead zone picture): x, y of the left then the right, -1..1
// (y up); false with no controller
static _Atomic int32_t raw_rx, raw_ry;  // (the controller's right stick before its dead zone)

bool input_raw_sticks(float out[4]) {
    SDL_Gamepad *p = pad;
    if (!p) return false;
    out[0] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
    out[1] = -SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
    out[2] = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX) / 32767.0f;
    out[3] = -SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY) / 32767.0f;
    return true;
}

SDL_Gamepad *input_gamepad(void) { return host_test ? NULL : pad; }  // (bindings.c: its button labels)

// Menu face buttons (Face buttons: Labels, the default): in the game's menus - while it isn't in play (game_in_play:
// the title screen, the pause menu, the map, its messages, cutscenes) - the four face buttons go by the controller's
// labels (bindings.c bind_face_label), not their bindings: the button marked A (Cross) confirms and B (Circle) goes
// back on any controller - the bottom / right one on an Xbox or PlayStation controller, the right / bottom one on a
// Switch controller - and X / Y are the ones marked so. In play they're their bindings (by position by default: the
// bottom one jumps on every controller). As with the menu keys, a button keeps the meaning it was pressed with until
// it's let go (A starting the game isn't also a jump). Nintendo / Xbox: the bindings everywhere, as before.
static uint8_t pad_menu[4];  // SDL_GAMEPAD_BUTTON_SOUTH, EAST, WEST, NORTH: pressed in a menu
static uint32_t pad_was;

// Controller buttons (and the triggers as buttons) -> Switch buttons through g_bind_pad; the sticks stay the sticks.
static void recompute_pad(void) {
    uint32_t host = test_pad;
    if (pad && !host_test) {
        for (int i = 0; i < SDL_GAMEPAD_BUTTON_COUNT; i++)
            if (SDL_GetGamepadButton(pad, (SDL_GamepadButton)i)) host |= 1u << i;
        int lt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER), rt = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        if (lt > 16000) host |= 1u << PADB_LTRIGGER;
        if (rt > 16000) host |= 1u << PADB_RTRIGGER;
        // a GameCube trigger's click at the end of its travel (misc3 / misc4: its L / R clicks), made
        // from a trigger pushed nearly all the way on a controller that doesn't report one
        if (lt > 29000 && !SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_MISC3)) host |= 1u << SDL_GAMEPAD_BUTTON_MISC3;
        if (rt > 29000 && !SDL_GamepadHasButton(pad, SDL_GAMEPAD_BUTTON_MISC4)) host |= 1u << SDL_GAMEPAD_BUTTON_MISC4;
    }
    uint32_t pressed = host & ~pad_was, menu_held = 0;
    pad_was = host;
    for (int f = 0; f < 4; f++) {
        if (pressed >> f & 1)
            pad_menu[f] = g_settings.face_buttons == FACE_LABELS && !game_in_play();
        if ((host >> f & 1) && pad_menu[f]) menu_held |= 1u << f;
    }
    uint64_t b = 0;
    uint32_t taken = menu_held;
    for (int i = 0; i < BIND_PAD_COUNT; i++)
        if (g_bind_pad[i] >= 0 && g_bind_pad[i] < PADB_HOST_COUNT && ((host & ~taken) >> g_bind_pad[i] & 1)) b |= 1ull << i;
    for (int f = 0; f < 4; f++) {
        if (menu_held >> f & 1) b |= 1ull << bind_face_label(0, f);
    }
    pad_buttons = b;
    if (!pad || host_test) {  // (a test's resting stick: through the dead zone as a real one)
        raw_rx = test_rx, raw_ry = test_ry;
        dead_zone(&pad_lx, &pad_ly, test_lx, test_ly, g_settings.deadzone[0]);
        straight_snap(&pad_lx, &pad_ly);
        dead_zone(&pad_rx, &pad_ry, test_rx, test_ry, g_settings.deadzone[1]);
        return;
    }
    dead_zone(&pad_lx, &pad_ly, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), -SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY),
              g_settings.deadzone[0]);
    straight_snap(&pad_lx, &pad_ly);
    raw_rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX), raw_ry = -SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY);
    dead_zone(&pad_rx, &pad_ry, raw_rx, raw_ry, g_settings.deadzone[1]);
}

// Forget held keys (the menu took focus); the gamepad is re-read on its next event.
void input_reset(void) {
    memset(keys_down, 0, sizeof keys_down);
    mouse_dx = mouse_dy = 0;
    recompute_keyboard();
}

// Rumble: runtime/hle/rumble.c plays the game's vibration on the controller; the event loop, which owns it, pumps
// it (here, after each event, and when it's idle). LARECOMP_NO_RUMBLE=1: none; scripted runs don't rumble.
static bool scripted_run(void);
void rumble_pump(SDL_Gamepad *pad, bool off);
void input_rumble_pump(void) {
    static int off = -1;
    if (off < 0) off = (getenv("LARECOMP_NO_RUMBLE") && atoi(getenv("LARECOMP_NO_RUMBLE"))) || scripted_run();
    rumble_pump(pad, off);
    static float dz_was[2] = {-1, -1};  // (a dead zone changed in the menu: the sticks again, resting or not)
    if (g_settings.deadzone[0] != dz_was[0] || g_settings.deadzone[1] != dz_was[1]) {
        dz_was[0] = g_settings.deadzone[0], dz_was[1] = g_settings.deadzone[1];
        recompute_pad();
    }
}

volatile int g_debug_frame_request;  // F9: dump the next frame's passes (build/pass_*.png) + draw log
volatile int g_pos_save_request;     // F8: note the player's position (runtime/hle/game.c, positions.txt)

// Events a test pushes (LARECOMP_HOST_INPUT type: / sdlkey: / sdlpad:) carry this device id: they go the whole way, menu first.
#define TEST_DEVICE 0x7E57u
static bool test_event(const SDL_Event *e) {
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: return e->key.which == TEST_DEVICE;
    case SDL_EVENT_TEXT_INPUT: return e->text.windowID == TEST_DEVICE;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP: return e->gbutton.which == TEST_DEVICE;
    case SDL_EVENT_MOUSE_MOTION: return e->motion.which == TEST_DEVICE;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: return e->button.which == TEST_DEVICE;
    default: return false;
    }
}

// Scripted test runs ignore the user's own input (a key or stick touched while a test drives the game spoils it):
// LARECOMP_NO_USER_INPUT=1, on by default whenever LARECOMP_INPUT, LARECOMP_HOST_INPUT or LARECOMP_BIND_TEST is set
// (LARECOMP_NO_USER_INPUT=0 lets it through again).
static bool scripted_run(void) {
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("LARECOMP_NO_USER_INPUT");
        on = v ? atoi(v) != 0 : (getenv("LARECOMP_INPUT") || getenv("LARECOMP_HOST_INPUT") || getenv("LARECOMP_BIND_TEST"));
        if (on) LOG("[input] scripted run: keyboard, mouse and controllers ignored\n");
    }
    return on;
}

bool input_user_blocked(const SDL_Event *e) {
    if (!scripted_run()) return false;
    if (test_event(e)) return false;  // (LARECOMP_HOST_INPUT type: / sdlkey: / sdlpad: - the test's own presses)
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT: case SDL_EVENT_TEXT_EDITING:
    case SDL_EVENT_MOUSE_MOTION: case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_GAMEPAD_ADDED: case SDL_EVENT_GAMEPAD_AXIS_MOTION: case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP: case SDL_EVENT_JOYSTICK_ADDED: case SDL_EVENT_JOYSTICK_AXIS_MOTION:
    case SDL_EVENT_JOYSTICK_BUTTON_DOWN: case SDL_EVENT_JOYSTICK_BUTTON_UP:
        return true;
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:  // (the player's pad on the desk moved the aim in tests; LARECOMP_REAL_GYRO=1:
        return !getenv("LARECOMP_REAL_GYRO");  // its gyro anyway, for looking at a real controller's data)
    default:
        return false;
    }
}

_Atomic uint64_t g_input_buttons;  // the Switch buttons the game was last given (runtime/hle/cheats.c: L3 for a hint)

// Controller family for the Controls tab's button names (bindings.c): 0 Nintendo / other / none, 1 Xbox, 2 PlayStation,
// 3 GameCube. LARECOMP_PAD_TYPE=xbox|playstation|nintendo|gamecube pretends one is
// attached (tests).
static _Atomic int pad_family;
// The open controller's SDL_GamepadType (-1: none) and its face buttons' SDL_GamepadButtonLabel (south, east, west,
// north), noted here on the event thread as it's opened or closed: the game's threads read these, never SDL - an SDL
// call there waits for SDL's joystick lock, and while the event thread held it the game stood still for up to a
// second at a time in its controller read (fill_state -> SDL_GetGamepadType, 2026-11-17).
static _Atomic int pad_type_now = -1, pad_label_now[4];
static uint32_t pad_id_now;  // (its vendor:product as noted: Steam Input's pad for another controller changes it)
int input_pad_label(int host) { return host >= 0 && host < 4 ? pad_label_now[host] : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN; }
int input_pad_type(void);
static void note_family(void) {
    pad_type_now = pad ? (int)SDL_GetGamepadType(pad) : -1;
    pad_id_now = pad ? (uint32_t)SDL_GetGamepadVendor(pad) << 16 | SDL_GetGamepadProduct(pad) : 0;
    for (int h = 0; h < 4; h++)
        pad_label_now[h] = pad ? (int)SDL_GetGamepadButtonLabel(pad, (SDL_GamepadButton)h) : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    int f = 0;
    switch (pad_type_now) {
        case SDL_GAMEPAD_TYPE_XBOX360: case SDL_GAMEPAD_TYPE_XBOXONE: f = 1; break;
        case SDL_GAMEPAD_TYPE_PS3: case SDL_GAMEPAD_TYPE_PS4: case SDL_GAMEPAD_TYPE_PS5: f = 2; break;
        default: break;
    }
    if (pad_type_now == SDL_GAMEPAD_TYPE_GAMECUBE) f = 3;
    if (f != pad_family)
        LOG("[input] controller family: %s\n", f == 1 ? "Xbox" : f == 2 ? "PlayStation" : f == 3 ? "GameCube" : "Nintendo / other");
    pad_family = f;
}

static void log_pad(void) {
    if (!pad) return;
    SDL_PropertiesID p = SDL_GetGamepadProperties(pad);
    const char *type = SDL_GetGamepadStringForType(SDL_GetGamepadType(pad));
    LOG("[input] gamepad: %s (%04x:%04x, type %s%s, rumble %s)\n", SDL_GetGamepadName(pad), SDL_GetGamepadVendor(pad),
        SDL_GetGamepadProduct(pad), type ? type : "unknown", SDL_GetGamepadSteamHandle(pad) ? ", through Steam Input" : "",
        SDL_GetBooleanProperty(p, SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false) ? "yes" : "no");
    static const char *const side[4] = {"bottom", "right", "left", "top"};  // (SDL_GAMEPAD_BUTTON_SOUTH ...)
    LOG("[input] menus: A (confirm) is its %s face button, B (back) its %s one; in play the bindings\n",
        side[bind_label_host(BIND_A) & 3], side[bind_label_host(BIND_B) & 3]);
}
// The open controller's SDL_GamepadType, -1 for none (the Controls tab);
// LARECOMP_PAD_TYPE pretends as for input_pad_family
int input_pad_type(void) {
    const char *e = getenv("LARECOMP_PAD_TYPE");
    if (e) return !strcmp(e, "xbox") ? SDL_GAMEPAD_TYPE_XBOXONE : !strcmp(e, "playstation") || !strcmp(e, "ps") ? SDL_GAMEPAD_TYPE_PS5 :
                  !strcmp(e, "nintendo") ? SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO :
                  !strcmp(e, "gamecube") ? SDL_GAMEPAD_TYPE_GAMECUBE : SDL_GAMEPAD_TYPE_STANDARD;
    return pad ? pad_type_now : -1;  // (as noted: note_family)
}
int input_pad_family(void) {
    static int env = -2;
    if (env == -2) {
        const char *e = getenv("LARECOMP_PAD_TYPE");
        env = !e ? -1 : !strcmp(e, "xbox") ? 1 : !strcmp(e, "playstation") || !strcmp(e, "ps") ? 2 :
              !strcmp(e, "gamecube") ? 3 : 0;
    }
    return env >= 0 ? env : pad_family;
}

// Every controller connected is open (SDL sends events only for open ones), and the one played with (`pad`) is the
// last one whose button was pressed or whose stick or trigger was pushed well over; at the start, the first one. Only
// the first one was opened before: with a DualSense and an Xbox controller both connected, the Xbox one did nothing in
// the game (2026-11-21).
#define PADS_MAX 8
static SDL_JoystickID pads_open[PADS_MAX];
static int pads_n;
static bool pad_is_open(SDL_JoystickID id) {
    for (int i = 0; i < pads_n; i++)
        if (pads_open[i] == id) return true;
    return false;
}
static void use_pad(SDL_Gamepad *p) {
    if (p == pad) return;
    pad = p;
    log_pad(); note_family(); motion_pad(pad);
    recompute_pad();  // (buttons held on the one before are let go)
}
// The controller in use is another one now, behind the same SDL gamepad: Steam Input moves controllers between its
// virtual pads (a DualSense switched off, the Steam Controller took over its pad - which kept the DualSense's
// PlayStation button icons: the type was only looked at as a pad was picked, 2026-11-27), or SDL remapped it. Its
// name, type and labels again: the button icons, the menus' A / B, the gyro.
static void pad_changed(const char *why) {
    if (!pad) return;
    LOG("[input] the controller in use changed behind its pad (%s)\n", why);
    log_pad(); note_family(); motion_pad(pad);
    recompute_pad();
}
static void open_pad(SDL_JoystickID id) {
    if (pad_is_open(id) || pads_n == PADS_MAX) return;
    SDL_Gamepad *g = SDL_OpenGamepad(id);
    if (!g) { LOG("[input] controller %u not opened: %s\n", (unsigned)id, SDL_GetError()); return; }
    pads_open[pads_n++] = id;
    LOG("[input] controller connected: %s (%d open)\n", SDL_GetGamepadName(g), pads_n);
    if (!pad) use_pad(g);
}
static void close_pad(SDL_JoystickID id) {
    int i = 0;
    while (i < pads_n && pads_open[i] != id) i++;
    if (i == pads_n) return;
    pads_open[i] = pads_open[--pads_n];
    SDL_Gamepad *g = SDL_GetGamepadFromID(id);
    LOG("[input] controller removed: %s (%d open)\n", g ? SDL_GetGamepadName(g) : "?", pads_n);
    bool was_used = g && g == pad;
    if (was_used) { motion_pad(NULL); pad = NULL; }
    if (g) SDL_CloseGamepad(g);
    if (!was_used) return;
    SDL_Gamepad *next = pads_n > 0 ? SDL_GetGamepadFromID(pads_open[0]) : NULL;
    if (next) use_pad(next);
    else note_family();
}

void input_handle_event(const SDL_Event *e) {
    static bool scanned;  // pads present at startup: their ADDED event may have come before the game's loop
    if (!scanned) {
        scanned = true;
        int n = 0;
        SDL_JoystickID *ids = SDL_GetGamepads(&n);
        for (int i = 0; ids && i < n; i++) open_pad(ids[i]);
        SDL_free(ids);
    }
    switch (e->type) {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP:
        if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F9 && !e->key.repeat) g_debug_frame_request = 1;
        if (e->type == SDL_EVENT_KEY_DOWN && e->key.scancode == SDL_SCANCODE_F8 && !e->key.repeat) g_pos_save_request = 1;
        if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat && !(e->key.scancode >= SDL_SCANCODE_F1 && e->key.scancode <= SDL_SCANCODE_F12))
            keys_last = true;  // (rumble.c: no rumble while playing on keys; the runtime's own F keys don't count)
        if (e->key.scancode < SDL_SCANCODE_COUNT) {
            keys_down[e->key.scancode] = e->type == SDL_EVENT_KEY_DOWN;
            if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat)
                key_menu[e->key.scancode] = !game_in_play();
            // a modifier as Menus: back - Left Alt: a B press as it's let go, if nothing else was pressed meanwhile
            // (Alt+Tab, Alt+Enter aren't back)
            if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat)
                back_pending = back_on_release(e->key.scancode) && key_menu[e->key.scancode];
            else if (e->type == SDL_EVENT_KEY_UP && back_on_release(e->key.scancode)) {
                if (back_pending && !game_in_play()) menu_b_from = sampling + 1, menu_b_to = sampling + 5;
                back_pending = false;
            }
        }
        recompute_keyboard();
        break;
    case SDL_EVENT_MOUSE_MOTION:
        if (mouse_captured) {
            mouse_dx += (int64_t)lroundf(e->motion.xrel * 256);
            mouse_dy += (int64_t)lroundf(e->motion.yrel * 256);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e->type == SDL_EVENT_MOUSE_BUTTON_DOWN) keys_last = true, back_pending = false;
        if (e->button.button >= 1 && e->button.button <= 5 && (e->type == SDL_EVENT_MOUSE_BUTTON_UP || game_in_play())) {
            keys_down[BIND_MOUSE_LEFT + e->button.button - 1] = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            recompute_keyboard();
        }
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (e->wheel.y != 0 && game_in_play()) {
            wheel_frames[e->wheel.y < 0] = 4;
            keys_down[e->wheel.y > 0 ? BIND_WHEEL_UP : BIND_WHEEL_DOWN] = 1;
            recompute_keyboard();
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        open_pad(e->gdevice.which);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        close_pad(e->gdevice.which);
        recompute_pad();
        break;
    case SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED: case SDL_EVENT_GAMEPAD_REMAPPED:
        if (pad && SDL_GetGamepadID(pad) == e->gdevice.which)
            pad_changed(e->type == SDL_EVENT_GAMEPAD_REMAPPED ? "its mapping changed" : "Steam Input");
        else if (pad_is_open(e->gdevice.which)) {
            SDL_Gamepad *g = SDL_GetGamepadFromID(e->gdevice.which);
            LOG("[input] %s (not in use) %s\n", g ? SDL_GetGamepadName(g) : "a controller",
                e->type == SDL_EVENT_GAMEPAD_REMAPPED ? "was remapped" : "is another controller now (Steam Input)");
        }
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: case SDL_EVENT_GAMEPAD_BUTTON_DOWN: case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || (e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION && abs(e->gaxis.value) > 20000)) {
            keys_last = false;
            SDL_JoystickID which = e->type == SDL_EVENT_GAMEPAD_AXIS_MOTION ? e->gaxis.which : e->gbutton.which;
            if ((!pad || SDL_GetGamepadID(pad) != which) && pad_is_open(which)) {  // (another controller picked up)
                SDL_Gamepad *g = SDL_GetGamepadFromID(which);
                if (g) use_pad(g);
            } else if (pad && e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN && ((int)SDL_GetGamepadType(pad) != pad_type_now ||
                       ((uint32_t)SDL_GetGamepadVendor(pad) << 16 | SDL_GetGamepadProduct(pad)) != pad_id_now))
                pad_changed("its type or ids changed");  // (in case no event said so)
        }
        recompute_pad();
        break;
    case SDL_EVENT_GAMEPAD_SENSOR_UPDATE:
        motion_event(e);  // (runtime/hle/motion.c: the gyro for the game's motion controls)
        break;
    }
    input_rumble_pump();  // (and from the event loop when it's idle)
}

// Scripted input for testing: LARECOMP_INPUT="frame:BUTTON:frames,..." (BUTTON = A,B,X,Y,L,R,ZL,ZR,PLUS,
// MINUS,LEFT,UP,RIGHT,DOWN, or STICK_UP/DOWN/LEFT/RIGHT, RSTICK_UP/DOWN/LEFT/RIGHT, STICK_<degrees>: full tilt at
// that angle, 0 = right, 90 = up).
static _Atomic uint64_t script_buttons;
static _Atomic int32_t script_lx, script_ly, script_rx, script_ry;

// Tests of the bindings, through them like a real player:
// LARECOMP_HOST_INPUT="frame:key:<SDL key name>:frames,frame:pad:<button>:frames,..." holds a host key / controller
//   button (names as in bros35.ini's bind_* lines: "Z", "Keypad 0", "south", "ltrigger"...);
//   "frame:lstick:<x>/<y>:frames" holds the controller's left stick there (raw SDL units, y up: a drifting stick);
//   "rstick" the right one.
// "frame:type:<text>" types <text> as real key events (down, text, up per character), through the overlay menu / name
//   entry first like a player's typing; "{Escape}" (any SDL key name) presses that key. No ',' or ':' in <text>.
// "frame:sdlpad:<button>:frames" / "frame:sdlkey:<key>:frames" hold a controller button / key as real events (down
//   at frame, up `frames` later): they reach menus and the on-screen keyboard first, as a player's would.
// "frame:shot:<name>" saves the window (game + menus) to build/<name>.png.
// "frame:mouse:<dx>/<dy>:frames" moves the mouse that many counts each frame (mouse aim; "key:Mouse Left" clicks).
// "frame:point:<x>/<y>" / "frame:click:<x>/<y>" put the pointer there (fractions of the window) / click there, as
//   real events.
// LARECOMP_BIND_TEST="frame:pad|key:<input>:<host>,..." starts a rebind capture of <input> (bind_* name: a, zl,
//   ls_up...) at that frame (the Controls tab shows it waiting) and presses <host> 90 frames later ("esc" cancels,
//   "wait" lets it time out; keys: names joined by '+', "E+1", held until 420 frames after the start - past the
//   countdown, which takes them); "frame:reset:pad|key" resets to the defaults.
static void push_key(SDL_Scancode sc, SDL_Keymod mod, bool down) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    e.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    e.key.which = TEST_DEVICE, e.key.scancode = sc, e.key.mod = mod, e.key.down = down;
    e.key.key = SDL_GetKeyFromScancode(sc, mod, false);
    SDL_PushEvent(&e);
}
char g_window_shot_request[256];  // test hook ("shot" in LARECOMP_INPUT): the presenter saves the next frame here

static void test_push(uint64_t frame, unsigned long start, unsigned long len, const char *dev, const char *arg) {
    SDL_Event e;
    memset(&e, 0, sizeof e);
    if (!strcmp(dev, "shot")) {
        if (frame == start) snprintf(g_window_shot_request, sizeof g_window_shot_request, "build/%s.png", arg);
        return;
    }
    if (!strcmp(dev, "sdlkey")) {
        if (frame == start || frame == start + len) push_key(SDL_GetScancodeFromName(arg), SDL_KMOD_NONE, frame == start);
        return;
    }
    if (!strcmp(dev, "point") || !strcmp(dev, "click")) {  // the pointer to x/y (fractions of the window), a left click
        float fx = 0, fy = 0;
        int n = 0, ww = 0, wh = 0;
        SDL_Window **ws = SDL_GetWindows(&n);
        SDL_Window *w = ws && n > 0 ? ws[0] : NULL;
        SDL_free(ws);
        if (frame != start || !w || sscanf(arg, "%f/%f", &fx, &fy) != 2 || !SDL_GetWindowSize(w, &ww, &wh)) {
            if (frame == start) LOG("[input] test: no pointer event (window %p, \"%s\")\n", (void *)w, arg);
            return;
        }
        LOG("[input] test: pointer %s at %.0f %.0f of %dx%d\n", dev, fx * ww, fy * wh, ww, wh);
        e.type = SDL_EVENT_MOUSE_MOTION, e.motion.windowID = SDL_GetWindowID(w), e.motion.which = TEST_DEVICE;
        e.motion.x = fx * ww, e.motion.y = fy * wh, e.motion.xrel = 20, e.motion.yrel = 0;
        SDL_PushEvent(&e);
        if (!strcmp(dev, "click")) {
            memset(&e, 0, sizeof e);
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN, e.button.windowID = SDL_GetWindowID(w), e.button.which = TEST_DEVICE;
            e.button.button = SDL_BUTTON_LEFT, e.button.down = true, e.button.clicks = 1, e.button.x = fx * ww, e.button.y = fy * wh;
            SDL_PushEvent(&e);
            e.type = SDL_EVENT_MOUSE_BUTTON_UP, e.button.down = false;
            SDL_PushEvent(&e);
        }
        return;
    }
    if (!strcmp(dev, "sdlpad")) {
        int b = bind_pad_from_name(arg);
        if (b < 0 || b >= SDL_GAMEPAD_BUTTON_COUNT || (frame != start && frame != start + len)) return;
        e.type = frame == start ? SDL_EVENT_GAMEPAD_BUTTON_DOWN : SDL_EVENT_GAMEPAD_BUTTON_UP;
        e.gbutton.which = TEST_DEVICE, e.gbutton.button = (Uint8)b, e.gbutton.down = frame == start;
        SDL_PushEvent(&e);
        return;
    }
    if (frame != start) return;
    LOG("[input] test: typing \"%s\"\n", arg);
    static char ascii[128][2];  // (a text event keeps a pointer to its text: these live on)
    for (const char *p = arg; *p; p++) {
        if (*p == '{' && strchr(p, '}')) {  // a named key
            char nm[32];
            size_t n = (size_t)(strchr(p, '}') - p - 1);
            snprintf(nm, sizeof nm, "%.*s", (int)(n < sizeof nm ? n : sizeof nm - 1), p + 1);
            SDL_Scancode sc = SDL_GetScancodeFromName(nm);
            push_key(sc, SDL_KMOD_NONE, true), push_key(sc, SDL_KMOD_NONE, false);
            p += n + 1;
            continue;
        }
        SDL_Keymod mod = SDL_KMOD_NONE;
        SDL_Scancode sc = SDL_GetScancodeFromKey((SDL_Keycode)tolower((unsigned char)*p), &mod);
        if (isupper((unsigned char)*p)) mod |= SDL_KMOD_LSHIFT;
        push_key(sc, mod, true);
        int c = *p & 0x7f;
        ascii[c][0] = (char)c;
        memset(&e, 0, sizeof e);
        e.type = SDL_EVENT_TEXT_INPUT, e.text.windowID = TEST_DEVICE, e.text.text = ascii[c];
        SDL_PushEvent(&e);
        push_key(sc, mod, false);
    }
}

static void host_test_frame(uint64_t frame) {
    static const char *hspec, *bspec;
    static int init;
    if (!init) { init = 1; hspec = getenv("LARECOMP_HOST_INPUT"); bspec = getenv("LARECOMP_BIND_TEST"); host_test = hspec; }
    char buf[2048];
    if (hspec) {
        uint8_t keys[BIND_KEY_HOST_COUNT] = {0};
        uint32_t padm = 0;
        int32_t sx = 0, sy = 0, rx = 0, ry = 0;
        snprintf(buf, sizeof buf, "%s", hspec);
        char *save = NULL;
        for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            unsigned long start = 0, len = 10;
            char dev[8] = "", name[400] = "";
            if (sscanf(tok, "%lu:%7[a-z]:%399[^:]:%lu", &start, dev, name, &len) < 3) continue;
            if (!strcmp(dev, "type") || !strcmp(dev, "sdlpad") || !strcmp(dev, "sdlkey") || !strcmp(dev, "shot") ||
                !strcmp(dev, "point") || !strcmp(dev, "click")) {
                test_push(frame, start, len, dev, name);
                continue;
            }
            if (frame < start || frame >= start + len) continue;
            if (!strcmp(dev, "key")) { int sc = bind_key_from_name(name); if (sc > 0 && sc < BIND_KEY_HOST_COUNT) keys[sc] = 1; }
            else if (!strcmp(dev, "lstick")) sscanf(name, "%d/%d", &sx, &sy);
            else if (!strcmp(dev, "rstick")) sscanf(name, "%d/%d", &rx, &ry);
            else if (!strcmp(dev, "mouse")) {
                float mx = 0, my = 0;
                sscanf(name, "%f/%f", &mx, &my);
                mouse_dx += (int64_t)lroundf(mx * 256), mouse_dy += (int64_t)lroundf(my * 256);
            }
            else { int h = bind_pad_from_name(name); if (h >= 0) padm |= 1u << h; }
        }
        bool kch = memcmp(keys, test_keys, sizeof keys) != 0, pch = padm != test_pad || sx != test_lx || sy != test_ly ||
                                                            rx != test_rx || ry != test_ry;
        for (int sc = 0; sc < BIND_KEY_HOST_COUNT; sc++)
            if (keys[sc] && !test_keys[sc]) key_menu[sc] = !game_in_play();  // (as a real key press)
        memcpy(test_keys, keys, sizeof keys);
        test_pad = padm;
        test_lx = sx, test_ly = sy, test_rx = rx, test_ry = ry;
        if (kch) recompute_keyboard();
        if (pch) recompute_pad();
    }
    if (bspec) {
        snprintf(buf, sizeof buf, "%s", bspec);
        char *save = NULL;
        for (char *tok = strtok_r(buf, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
            unsigned long start = 0;
            char dev[8] = "", in[16] = "", host[40] = "";
            if (sscanf(tok, "%lu:%7[a-z]:%15[a-z_]:%39[^:]", &start, dev, in, host) < 3) continue;
            if (!strcmp(dev, "reset")) { if (frame == start) bind_reset(!strcmp(in, "key") ? BIND_DEV_KEY : BIND_DEV_PAD); continue; }
            int d = !strcmp(dev, "key") ? BIND_DEV_KEY : BIND_DEV_PAD;
            if (frame == start) {
                LOG("[input] test: capture %s %s\n", dev, in);
                bind_capture_begin(d, bind_slot_from_name(in));
            }
            if (d == BIND_DEV_KEY && strcmp(host, "esc") && strcmp(host, "wait") &&
                (frame == start + 90 || frame == start + 420)) {  // (the keys down, then up past the countdown)
                char names[40];
                snprintf(names, sizeof names, "%s", host);
                char *ks = NULL;
                for (char *nm = strtok_r(names, "+", &ks); nm; nm = strtok_r(NULL, "+", &ks)) {
                    int sc = bind_key_from_name(nm);
                    SDL_Event e;
                    memset(&e, 0, sizeof e);
                    if (sc >= BIND_MOUSE_LEFT && sc <= BIND_MOUSE_X2) {
                        e.type = frame == start + 90 ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
                        e.button.button = (Uint8)(sc - BIND_MOUSE_LEFT + 1);
                    } else {
                        e.type = frame == start + 90 ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                        e.key.scancode = (SDL_Scancode)sc;
                    }
                    bind_capture_event(&e);
                }
                continue;
            }
            if (frame > start && frame < start + 1200) bind_capture_active(NULL, NULL, NULL);  // (its countdown ends)
            if (frame == start + 90 && strcmp(host, "wait")) {
                SDL_Event e;
                memset(&e, 0, sizeof e);
                if (!strcmp(host, "esc")) {
                    e.type = SDL_EVENT_KEY_DOWN;
                    e.key.scancode = SDL_SCANCODE_ESCAPE;
                } else {
                    int h = bind_pad_from_name(host);
                    if (h >= PADB_LTRIGGER) {
                        e.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
                        e.gaxis.axis = h == PADB_LTRIGGER ? SDL_GAMEPAD_AXIS_LEFT_TRIGGER : SDL_GAMEPAD_AXIS_RIGHT_TRIGGER;
                        e.gaxis.value = 32767;
                    } else {
                        e.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
                        e.gbutton.button = (Uint8)h;
                    }
                }
                bind_capture_event(&e);
            }
        }
    }
}

static uint64_t g_pad_obj;
RT_ON_RESET(input_reboot_reset) { g_pad_obj = 0; }  // (reboot: the controller object was guest memory)
void input_frame(uint64_t frame) {
    // (once: the real controller's gyro read directly, for Steam Input's virtual pad - not in scripted runs, as SDL's
    // sensor events)
    motion_init(!scripted_run() || getenv("LARECOMP_REAL_GYRO"));
    if (g_pad_obj && getenv("LARECOMP_DUMP_PAD") && frame % 600 == 0) {
        const uint8_t *m = (const uint8_t *)(uintptr_t)(g_pad_obj - 0x98);
        LOG("[pad] mgr %llx 4e0=%u 4e4=%u 4e8=%u 548=%#x 54c..=%02x %02x %02x 56c=%02x\n", g_pad_obj - 0x98,
            *(uint32_t *)(m + 0x4e0), *(uint32_t *)(m + 0x4e4), *(uint32_t *)(m + 0x4e8), *(uint32_t *)(m + 0x548),
            m[0x54c], m[0x54d], m[0x54e], m[0x56c]);
        for (int i = 0; i < 9; i++) {
            const uint8_t *o = m + 0x98 + 0x48 * i;
            uint64_t player = *(uint64_t *)(m + 0x10 * i);
            LOG("[pad]  ctl%d id %#x style %#x btn %#x conn %d %d | player %llx [8]=%u\n", i, *(uint32_t *)(o + 8),
                *(uint32_t *)(o + 0xc), *(uint32_t *)(o + 0x14), o[0x44], o[0x45], player,
                player ? *(uint32_t *)(uintptr_t)(player + 8) : 0);
        }
    }
    extern void watch_arm(void);
    watch_arm();
    for (int i = 0; i < 2; i++)  // a wheel notch's binding lets go
        if (wheel_frames[i] && !--wheel_frames[i]) { keys_down[i ? BIND_WHEEL_DOWN : BIND_WHEEL_UP] = 0; recompute_keyboard(); }
    host_test_frame(frame);
    motion_frame(frame);  // (LARECOMP_GYRO_TEST)
    const char *spec = getenv("LARECOMP_INPUT");
    if (!spec) return;
    {   // LARECOMP_INPUT_CLOCK=<hz>: the script's frames are 1/<hz> s since the first frame, not presented frames
        // (the same script at any frame rate: LARECOMP_INPUT_CLOCK=60 at 120 fps)
        static int hz = -1;
        static uint64_t t0;
        if (hz < 0) hz = getenv("LARECOMP_INPUT_CLOCK") ? atoi(getenv("LARECOMP_INPUT_CLOCK")) : 0;
        if (hz > 0) {
            if (!t0) t0 = plat_now_ns();
            frame = (plat_now_ns() - t0) * hz / 1000000000ull;
        }
    }
    static const char *const names[] = {"A", "B", "X", "Y", "LSTICK", "RSTICK", "L", "R", "ZL", "ZR", "PLUS",
                                        "MINUS", "LEFT", "UP", "RIGHT", "DOWN"};
    uint64_t b = 0;
    int32_t lx = 0, ly = 0, rx = 0, ry = 0;
    static char buf[16384];  // (long scripted sessions: the perf walk is ~4 KB)
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        unsigned long start = 0, len = 10;
        char name[32] = "";
        if (sscanf(tok, "%lu:%31[A-Z_0-9]:%lu", &start, name, &len) < 2) continue;
        if (frame < start || frame >= start + len) continue;
        if (!strcmp(name, "STICK_UP")) ly = 32767;
        else if (!strcmp(name, "STICK_DOWN")) ly = -32767;
        else if (!strcmp(name, "STICK_LEFT")) lx = -32767;
        else if (!strcmp(name, "STICK_RIGHT")) lx = 32767;
        else if (!strcmp(name, "RSTICK_UP")) ry = 32767;
        else if (!strcmp(name, "RSTICK_DOWN")) ry = -32767;
        else if (!strcmp(name, "RSTICK_LEFT")) rx = -32767;
        else if (!strcmp(name, "RSTICK_RIGHT")) rx = 32767;
        else if (!strncmp(name, "STICK_", 6) && name[6] >= '0' && name[6] <= '9') {
            double r = atoi(name + 6) * 3.14159265358979 / 180;
            lx = (int32_t)lround(cos(r) * 32767), ly = (int32_t)lround(sin(r) * 32767);
        }
        for (int i = 0; i < 16; i++) if (!strcmp(name, names[i])) b |= 1ull << i;
    }
    script_buttons = b;
    script_lx = lx;
    script_ly = ly;
    script_rx = rx;
    script_ry = ry;
}

extern bool menu_input_captured(void);  // runtime/ui/menu.mm: overlay menu or name entry up (it has the keys / pad)


static int32_t clamp_axis(int32_t v) { return v > 32767 ? 32767 : v < -32767 ? -32767 : v; }

// NpadFullKeyState / NpadHandheldState / NpadJoy*State share this layout (0x28 bytes):
// {int64 sampling, u64 buttons, AnalogStick L {x,y}, AnalogStick R {x,y}, u32 attributes}
static void input_late_connect(void);
static void fill_state(Cpu *c) {
    uint64_t t_start = SDL_GetTicksNS();
    uint8_t *s = (uint8_t *)(uintptr_t)c->x[0];
    uint32_t id = *(uint32_t *)(uintptr_t)c->x[1];
    memset(s, 0, 0x28);
    *(int64_t *)s = ++sampling;
    static int nlog;
    if (nlog < 6 && (sampling % 600) == 1) { nlog++; LOG("[input] GetNpadState id %#x lr %llx\n", id, c->x[30]); }
    // (debug) LARECOMP_LOG_PADIDS=1: every GetNpadState id the game asks for, and whether the id filter below fills
    // it - every other id gets the state just zeroed above back (its buttons stay 0 for ever). BUG-007 round-5:
    // which controller state does the phone menu's button check read? Per id: first ask, then one line per second.
    extern int rt_operation_mode(void);
    static int padids = -1;
    if (padids < 0) padids = getenv("LARECOMP_LOG_PADIDS") != NULL;
    if (padids) {
        static struct { uint32_t id; uint64_t at; } seen[8];
        static int nseen;
        int slot = -1;
        for (int i = 0; i < nseen; i++) if (seen[i].id == id) slot = i;
        if (slot < 0 && nseen < 8) slot = nseen++;
        if (slot >= 0 && (!seen[slot].at || sampling - seen[slot].at >= 60)) {
            seen[slot].at = sampling;
            LOG("[input] GetNpadState id %#x %s (sampling %lld, lr %llx)\n", id,
                id == 0 || (id == 0x20 && rt_operation_mode() == 0) ? "filled" : "NOT filled - zero state",
                (long long)sampling, (unsigned long long)c->x[30]);
        }
    }
    // docked: only player 1 (FullKey); handheld operation (TWEWY, services/am.c): the handheld controller too - the
    // game's own button checks (NPadController: GetButtonDown("Fire1") on TAP: NEXT, the field's stick) read it
    if (id != 0 && !(id == 0x20 && rt_operation_mode() == 0)) return;
    extern uint64_t g_watch_lo, g_watch_hi;
    if (id == 0 && !g_pad_obj) g_pad_obj = c->x[1] - 8;
    if (id == 0 && !g_watch_lo && getenv("LARECOMP_WATCH_PAD")) {
        unsigned lo = 0x98 + 0x10, hi = 0x98 + 0x48;  // offsets from the controller manager
        sscanf(getenv("LARECOMP_WATCH_PAD"), "%x,%x", &lo, &hi);
        g_watch_lo = c->x[1] - 8 - 0x98 + lo;
        g_watch_hi = c->x[1] - 8 - 0x98 + hi;
        LOG("[input] watching controller object %llx\n", c->x[1] - 8);
    }
    bool menu = menu_input_captured();  // the overlay menu / name entry has the controls (typing there isn't for the game)
    uint64_t b = menu ? script_buttons : key_buttons | pad_buttons | script_buttons;
    if (!menu && sampling >= menu_b_from && sampling < menu_b_to) b |= 1ull << BTN_B;  // (Left Alt let go: back)
    int32_t lx = clamp_axis((menu ? 0 : key_lx + pad_lx) + script_lx);
    int32_t ly = clamp_axis((menu ? 0 : key_ly + pad_ly) + script_ly);
    int32_t rx = clamp_axis((menu ? 0 : key_rx + pad_rx + mouse_rx) + script_rx);
    int32_t ry = clamp_axis((menu ? 0 : key_ry + pad_ry + mouse_ry) + script_ry);
    static long stick_log = -2;  // (debug) LARECOMP_LOG_STICKS=<n>: the sticks the game gets, every n-th read
    if (stick_log == -2) stick_log = getenv("LARECOMP_LOG_STICKS") ? atol(getenv("LARECOMP_LOG_STICKS")) : 0;
    if (stick_log > 0 && sampling % stick_log == 0) LOG("[input] sticks %d %d  %d %d\n", lx, ly, rx, ry);
    // stick directions also appear as buttons (bits 16-23)
    if (lx < -16000) b |= 1ull << 16;
    if (ly > 16000) b |= 1ull << 17;
    if (lx > 16000) b |= 1ull << 18;
    if (ly < -16000) b |= 1ull << 19;
    if (rx < -16000) b |= 1ull << 20;
    if (ry > 16000) b |= 1ull << 21;
    if (rx > 16000) b |= 1ull << 22;
    if (ry < -16000) b |= 1ull << 23;
    {   // TWEWY: the gamepad layer takes what it uses (menus: D-pad + A drive a highlight over the game's buttons)
        extern uint64_t twewy_filter_buttons(uint64_t b);
        extern void twewy_set_stick(int32_t lx, int32_t ly, int32_t rx, int32_t ry);
        twewy_set_stick(lx, ly, rx, ry);
        extern void twewy_input_context(Cpu *c);
        twewy_input_context(c);
        input_late_connect();
        b = twewy_filter_buttons(b);
    }
    *(uint64_t *)(s + 8) = b;
    extern _Atomic uint64_t g_input_buttons;
    g_input_buttons = b;
    static uint64_t last_b;
    if (b != last_b && getenv("LARECOMP_INPUT")) LOG("[input] id %#x buttons %#llx (sampling %lld, lr %llx)\n", id, (unsigned long long)b, (long long)sampling, c->x[30]);
    last_b = b;
    *(int32_t *)(s + 16) = lx;
    *(int32_t *)(s + 20) = ly;
    *(int32_t *)(s + 24) = rx;
    *(int32_t *)(s + 28) = ry;
    *(uint32_t *)(s + 32) = 1;  // IsConnected
    uint64_t took = SDL_GetTicksNS() - t_start;  // (the game waits for this read: it stood still up to a second here)
    static int nslow;
    if (took > 50000000ull && nslow++ < 40)
        LOG("[slow] the game's controller read took %llu ms\n", (unsigned long long)(took / 1000000));
}

HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_16NpadFullKeyStateERKj", hid_state_fullkey) { fill_state(c); }
HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyDualStateERKj", hid_state_dual) { fill_state(c); }
HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_16NpadJoyLeftStateERKj", hid_state_left) { fill_state(c); }
HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_17NpadHandheldStateERKj", hid_state_handheld) { fill_state(c); }
HLE_FUNC("_ZN2nn3hid12GetNpadStateEPNS0_17NpadJoyRightStateERKj", hid_state_right) { fill_state(c); }

// FullKey for player 1 only (we report docked mode, where Handheld is unavailable)
HLE_FUNC("_ZN2nn3hid15GetNpadStyleSetERKj", hid_style_set) {
    uint32_t id = *(uint32_t *)(uintptr_t)c->x[0];
    static int nlog;
    if (nlog++ < 4) LOG("[input] GetNpadStyleSet id %#x\n", id);
    // docked: a full controller on No1; handheld (TWEWY's default, services/am.c): the handheld controller too
    extern int rt_operation_mode(void);
    c->x[0] = id == 0 ? 1 : id == 0x20 && rt_operation_mode() == 0 ? 2 : 0;
}

// BindNpadStyleSetUpdateEvent(id, SystemEventType*, clear mode): signaled once so the game sees a
// controller connected.
#include "../kernel.h"
// ... and once more a few seconds in (input_late_connect, from the controller read at presented frame 300), as a Pro
// Controller paired after the game started: TWEWY's controller manager (HnLib.NPadController) takes the first signal
// before its listeners are set up, so player 1 never joined its connected controllers - and in handheld operation with
// no paired controller the game keeps to touch (AppInputBehaviour.UpdateControllDevice: Touch style, the sticks off).
static KEvent *g_style_events[8];
static int g_nstyle_events;
static void input_late_connect(void) {
    static bool done;
    extern uint64_t renderer_present_count(void);
    if (done || renderer_present_count() < 300) return;
    done = true;
    pthread_mutex_lock(&g_klock);
    for (int i = 0; i < g_nstyle_events; i++) kernel_signal(g_style_events[i]);
    pthread_mutex_unlock(&g_klock);
    LOG("[input] controllers announced again (%d style set events): the paired controller joins late\n", g_nstyle_events);
}
HLE_FUNC("_ZN2nn3hid27BindNpadStyleSetUpdateEventERKjPNS_2os15SystemEventTypeENS3_14EventClearModeE", hid_bind_style_event) {
    uint32_t w, r;
    KEvent *ev = kernel_create_event_pair(&w, &r);
    pthread_mutex_lock(&g_klock);
    kernel_signal(ev);
    if (g_nstyle_events < 8) g_style_events[g_nstyle_events++] = ev;
    pthread_mutex_unlock(&g_klock);
    uint64_t clear_mode = c->x[2];
    c->x[0] = c->x[1];
    c->x[1] = r;
    c->x[2] = 0;
    c->x[3] = clear_mode;
    guest_call(c, guest_sym("_ZN2nn2os33AttachReadableHandleToSystemEventEPNS0_15SystemEventTypeEjbNS0_14EventClearModeE"));
    LOG("[input] style set update event bound\n");
}

// Vibration devices (the SDK's vibration node graph stays recompiled; its values reach hid's SendVibrationValue,
// runtime/services/hid_set.c, and the controller through input_set_vibration).
HLE_FUNC("_ZN2nn3hid25InitializeVibrationDeviceERKNS0_21VibrationDeviceHandleE", hid_init_vibration) { (void)c; }
HLE_FUNC("_ZN2nn3hid25GetVibrationDeviceHandlesEPNS0_21VibrationDeviceHandleEiRKjNS_4util10BitFlagSetILi32ENS0_12NpadStyleTagEEE", hid_vibration_handles) {
    uint32_t *out = (uint32_t *)(uintptr_t)c->x[0];
    int n = (int)c->x[1] < 2 ? (int)c->x[1] : 2;
    uint32_t id = *(uint32_t *)(uintptr_t)c->x[2];
    for (int i = 0; i < n; i++) out[i] = (id & 0xFF) << 8 | (uint32_t)i | 0x03000000u;  // type, player, position
    c->x[0] = (uint64_t)n;
}
HLE_FUNC("_ZN2nn3hid22GetVibrationDeviceInfoEPNS0_19VibrationDeviceInfoERKNS0_21VibrationDeviceHandleE", hid_vibration_info) {
    uint32_t *info = (uint32_t *)(uintptr_t)c->x[0];
    uint32_t h = *(uint32_t *)(uintptr_t)c->x[1];
    info[0] = 1;        // VibrationDeviceType_LinearResonantActuator
    info[1] = h & 1;    // position: left / right
}
