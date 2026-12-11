#define _GNU_SOURCE
// TWEWY -Final Remix- (Unity 2017.2.1p3, IL2CPP; v1.0.0, main build-id 2a5408063198b646): game-specific hooks.
// Targets come from the IL2CPP dump (RECON.md): main-relative RVAs + MAIN_BASE. Each hook checks the function is in
// this game code (dispatch_lookup) before hle_override, so another version fails loudly instead of patching blind.
#include "../rt.h"
#include "../hle.h"
#include "touch.h"
#include "../input_bind.h"
#include "../settings.h"
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

// The Controller Applet (nn::hid::ShowControllerSupport): docked, the game asks for a controller at boot and again
// when play starts (the Eden stickgyro setup had to click it away). Answer at once: one player, on Npad No1.
// ControllerSupportResultInfo: int8 playerCount @0, int32 selectedId @4. Returns nn::Result (0 = success).
static void controller_support_answer(Cpu *c, uint64_t info) {
    static int logged;
    if (info) {
        *(int8_t *)(uintptr_t)info = 1;
        *(int32_t *)(uintptr_t)(info + 4) = 0;  // NpadId No1
    }
    if (logged++ < 5) LOG("[twewy] Controller Applet answered: 1 player, Npad No1\n");
    c->x[0] = 0;
}
HLE_FUNC("_ZN2nn3hid21ShowControllerSupportEPNS0_27ControllerSupportResultInfoERKNS0_20ControllerSupportArgE",
         twewy_show_controller_support) { controller_support_answer(c, c->x[0]); }
HLE_FUNC("_ZN2nn3hid21ShowControllerSupportERKNS0_20ControllerSupportArgE", twewy_show_controller_support_noinfo) {
    controller_support_answer(c, 0);
}

// main-relative RVAs from the IL2CPP dump (RECON.md); each must be a function start in this game code
__attribute__((unused)) static bool hook(uint64_t rva, HostFn fn, const char *name) {
    uint64_t a = MAIN_BASE + rva;
    if (!dispatch_lookup(a)) {
        LOG("[twewy] %s (%#llx) isn't a function in this game code: not hooked\n", name, (unsigned long long)a);
        return false;
    }
    hle_override(a, fn, name);
    return true;
}

// ---- Joy-Con setup screens, gone (gamepad play has no gyro pointer to calibrate)
// UIGyroSensorCheckLayout (the gyro check: the Joy-Con laid flat) and UIPointerReset (the pointer reset: the Joy-Con
// aimed at the screen's centre): state machines, mState @0x18: 0 checking, 1 CheckOK, 2 WaitExit. Their check
// step reports OK at once; the game's own success animation and exit (UpdateCheckOK) then run as usual.
#define TWEWY_HOOK __attribute__((visibility("default"), used))  // (called from the game code library)
TWEWY_HOOK void twewy_gyro_check(Cpu *c) {  // UIGyroSensorCheckLayout.UpdateGyroCheck (tools/patches.py)
    *(int32_t *)(uintptr_t)(c->x[0] + 0x18) = 1;
    *(float *)(uintptr_t)(c->x[0] + 0x3C) = 0;  // mWaitTime
}
// UIResetPointer (the prompt to aim the Joy-Con at the screen's centre, over the screen for 5 s each
// time the pointer resets - again and again on the new game's TIPS pages, where A's touches flip the control style):
// its fade-in goes straight to Hide (mState @0x20 = 3), nothing shown.
TWEWY_HOOK void twewy_reset_pointer_skip(Cpu *c) {
    *(int32_t *)(uintptr_t)(c->x[0] + 0x20) = 3;
    static int logged;
    if (logged++ < 3) LOG("[twewy] Joy-Con pointer reset guide skipped\n");
}
TWEWY_HOOK void twewy_pointer_check(Cpu *c) {  // UIPointerReset.UpdatePointerCheck (tools/patches.py)
    *(int32_t *)(uintptr_t)(c->x[0] + 0x18) = 1;
    *(float *)(uintptr_t)(c->x[0] + 0x38) = 0;  // mWaitTime
    static int logged;
    if (!logged++) LOG("[twewy] Joy-Con pointer setup screen skipped\n");
}

// ---- the operation manual (UIOperationsManualLayout.Update, tools/patches.py wrap_fn): the object while it is up -
// mCurrentPage @0x48 (0 start, 1 page 2, 2 last), its arrows / back / decide (ButtonLayout @0x70 left, 0x78 right,
// 0x80 back, 0x88 decide: CollisionRect @0x18, mScreenCollisionPos @0x2c) - so A can press its own buttons.
static uint64_t g_manual, g_manual_frame;
extern uint64_t renderer_present_count(void);
TWEWY_HOOK void twewy_manual_update(Cpu *c) {
    g_manual = c->x[0], g_manual_frame = renderer_present_count();
    static int last_page = -1;
    int page = *(int32_t *)(uintptr_t)(g_manual + 0x48);
    if (page != last_page) {
        last_page = page;
        static const char *const nm[4] = {"left", "right", "back", "decide"};
        for (int i = 0; i < 4; i++) {
            uint64_t bl = *(uint64_t *)(uintptr_t)(g_manual + 0x70 + 8 * i);
            if (bl < GUEST_LO || bl >= GUEST_HI) continue;
            const float *r = (const float *)(uintptr_t)(bl + 0x18), *sp = (const float *)(uintptr_t)(bl + 0x2c);
            LOG("[twewy] manual page %d: %s rect %.0f,%.0f %.0fx%.0f screen %.0f,%.0f offset %.0f,%.0f\n", page, nm[i],
                r[0], r[1], r[2], r[3], sp[0], sp[1], sp[2], sp[3]);
        }
    }
}

// ---- (debug) TWEWY_LOG_TEXT: the strings the game puts on screen (TextMesh.set_text / UI.Text.set_text, tools/patches.py
// wrap_fn; x1 = the string: length @0x10, UTF-16 @0x14), each new one once (the last 32 remembered) - the story's lines and
// the mission text in the log, for scripted runs to know where the story is.
TWEWY_HOOK void twewy_set_text(Cpu *c) {
    static int on = -1;
    if (on < 0) on = getenv("TWEWY_LOG_TEXT") != NULL;
    uint64_t str = c->x[1];
    if (!on || str < GUEST_LO || str >= GUEST_HI) return;
    int32_t n = *(int32_t *)(uintptr_t)(str + 0x10);
    if (n <= 0 || n > 400) return;
    char buf[1300];
    int o = 0;
    const uint16_t *u = (const uint16_t *)(uintptr_t)(str + 0x14);
    for (int i = 0; i < n && o < (int)sizeof buf - 4; i++) {
        uint32_t ch = u[i];
        if (ch == '\n' || ch == '\r') buf[o++] = '|';
        else if (ch < 0x80) buf[o++] = ch >= 32 ? (char)ch : ' ';
        else if (ch < 0x800) buf[o++] = (char)(0xC0 | ch >> 6), buf[o++] = (char)(0x80 | (ch & 0x3F));
        else buf[o++] = (char)(0xE0 | ch >> 12), buf[o++] = (char)(0x80 | ((ch >> 6) & 0x3F)), buf[o++] = (char)(0x80 | (ch & 0x3F));
    }
    buf[o] = 0;
    static uint64_t seen[32];
    static int si;
    uint64_t h = 1469598103934665603ull;
    for (int i = 0; i < o; i++) h = (h ^ (uint8_t)buf[i]) * 1099511628211ull;
    for (int i = 0; i < 32; i++) if (seen[i] == h) return;
    seen[si++ & 31] = h;
    LOG("[twewy] text: \"%s\" (frame %llu)\n", buf, (unsigned long long)renderer_present_count());
}

// ---- the menus' touch rectangles (UITouchControl.isClickRect / isActiveRect, tools/patches.py wrap_fn): the pin list's
// rows, the shop's items, the chapter plates.. are no SpriteButtons but rectangles each menu asks UITouchControl about
// every frame (its Rect in s0-s3, in the touch position's space: UITouchControl.mPosition @0x14). Recorded here per
// frame - the menu layer's other targets. (debug) TWEWY_LOG_RECTS: every 120 frames, the rectangles and the position.
static void rect_target(const float r[4], uint64_t f);
static float g_regi_x = 1082, g_regi_y = 338;  // (the register's centre, touch coordinates)
// The Pins menu's bin (selling a pin - the money pins are for that; 2026-12-07: a pin could not be moved to the trash):
// dustfunc's isClickRect (return address 0x1ef37c; 824,72 136x136 in the touch rects' space). While a pin is carried it is
// a target of its own (twewy_badge_update): the game's button there vanishes as the pin hovers over the bin, and the
// highlight - and the carried pin - fell back to the stockpile's first cell.
static float g_bin_r[4];
static uint64_t g_bin_frame, g_bin_tf;  // (the bin's rect last seen; the bin target last added)
static const char g_bin_name[] = "bin";
static bool g_bin_return;          // (a pin put on the bin: once the sell window has closed, back to where it was picked
static float g_bin_rx, g_bin_ry;   //  up - the next pin there after a sale, the pin itself after CANCEL)
static int g_carry;  // (defined with the carry below)
#define MAX_TRECTS 64
typedef struct { float x, y, w, h; uint64_t frame; } TouchRect;
static TouchRect g_trect[MAX_TRECTS];
static uint64_t g_go_frame, g_go_obj;  // (the game over menu: last frame it asked, its BattleGameOver)
static float g_go_rect[8][4];
static int g_go_n;
static int g_ntrect;
static float g_trect_pos[2];

TWEWY_HOOK void twewy_gameover_select(Cpu *c) {  // (BattleGameOver.Func_SelectMenu: its menu is up - tools/patches.py)
    uint64_t f = renderer_present_count();
    if (f - g_go_frame > 30) LOG("[twewy] game over menu: up (cursor %d; d-pad moves it, A chooses)\n",
                                 c->x[0] >= GUEST_LO && c->x[0] < GUEST_HI ? *(int32_t *)(uintptr_t)(c->x[0] + 0xA0) : -1);
    if (c->x[0] >= GUEST_LO && c->x[0] < GUEST_HI) {
        g_go_obj = c->x[0], g_go_frame = f;
        static int last = -99;  // (the game moves its cursor too - its default row once the menu is in: logged as it changes)
        int now = *(int32_t *)(uintptr_t)(c->x[0] + 0xA0);
        if (now != last) { last = now; LOG("[twewy] game over menu: cursor %d\n", now); }
    }
}
TWEWY_HOOK void twewy_touch_rect(Cpu *c) {
    float r[4];
    for (int i = 0; i < 4; i++) { uint32_t u = (uint32_t)c->v[i]; memcpy(&r[i], &u, 4); }
    uint64_t f = renderer_present_count();
    if (c->x[0] >= GUEST_LO && c->x[0] < GUEST_HI) memcpy(g_trect_pos, (const void *)(uintptr_t)(c->x[0] + 0x14), 8);
    int slot = -1;
    for (int i = 0; i < g_ntrect; i++) {
        if (g_trect[i].x == r[0] && g_trect[i].y == r[1] && g_trect[i].w == r[2] && g_trect[i].h == r[3]) { slot = i; break; }
        if (f - g_trect[i].frame > 2 && slot < 0) slot = i;
    }
    if (slot < 0 && g_ntrect < MAX_TRECTS) slot = g_ntrect++;
    if (slot >= 0) g_trect[slot] = (TouchRect){r[0], r[1], r[2], r[3], f};
    {   // (the Pins menu's bin: dustfunc's hit test)
        uint64_t lb = c->x[30] - MAIN_BASE;
        if ((lb == 0x1ef37c || lb == 0x1ef3c0) && r[0] > 600 && r[1] < 200 && r[2] > 80 && r[3] > 80)
            memcpy(g_bin_r, r, sizeof g_bin_r), g_bin_frame = f;
    }
    if (c->x[30] - MAIN_BASE == 0x2e0120) g_regi_x = (r[0] + r[2] / 2) * 1.125f + 83.1f, g_regi_y = (r[1] + r[3] / 2) * 1.125f - 17.5f;
    // (2026-12-01) the battle's GAME OVER menu (BattleGameOver: five rows - retry, change pins and retry, retry at Easy, escape,
    // quit to the title) asks its rows here. It has its own cursor (CursorID @0xA0): no menu-layer targets - the menu layer's default
    // was a middle row and A on it chose the retry at Easy (the test game went to Easy unseen). The d-pad moves the game's
    // cursor and A chooses its row (twewy_filter_buttons).
    {
        uint64_t lr = c->x[30] - MAIN_BASE;
        if (lr >= 0x24DA80 && lr < 0x250990) {
            if (f - g_go_frame > 30) {  // (a new game over: its object, its rows anew)
                Cpu saved = *c;
                guest_call(c, MAIN_BASE + 0x24DA80);  // BattleGameOver.GetBattleGameOver()
                g_go_obj = c->x[0] >= GUEST_LO && c->x[0] < GUEST_HI ? c->x[0] : 0;
                *c = saved;
                g_go_n = 0;
                LOG("[twewy] game over menu: the game's cursor (d-pad moves it, A chooses)\n");
            }
            g_go_frame = f;
            int k = -1;
            for (int i = 0; i < g_go_n; i++) if (g_go_rect[i][1] == r[1] && g_go_rect[i][0] == r[0]) k = i;
            if (k < 0 && g_go_n < 8) k = g_go_n++;
            if (k >= 0) memcpy(g_go_rect[k], r, sizeof r);
            return;
        }
    }
    rect_target(r, f);
    {   // (debug, with TWEWY_LOG_RECTS) each new caller (the return address: the menu method asking)
        static uint64_t callers[64];
        static int nc;
        static int lg = -1;
        if (lg < 0) lg = getenv("TWEWY_LOG_RECTS") != NULL;
        uint64_t lr = c->x[30];
        int known = 0;
        for (int i = 0; i < nc; i++) known |= callers[i] == lr;
        if (lg && !known && nc < 64) {
            callers[nc++] = lr;
            LOG("[twewy] touch rect caller 0x%llx: %.1f,%.1f %.1fx%.1f (frame %llu)\n", (unsigned long long)(lr - MAIN_BASE),
                r[0], r[1], r[2], r[3], (unsigned long long)f);
        }
    }
    static int log = -1;
    if (log < 0) log = getenv("TWEWY_LOG_RECTS") != NULL;
    static uint64_t last;
    if (log && f / 120 != last) {
        last = f / 120;
        for (int i = 0; i < g_ntrect; i++)
            if (f - g_trect[i].frame <= 2)
                LOG("[twewy] touch rect %.1f,%.1f %.1fx%.1f (position %.1f,%.1f, frame %llu)\n", g_trect[i].x, g_trect[i].y,
                    g_trect[i].w, g_trect[i].h, g_trect_pos[0], g_trect_pos[1], (unsigned long long)f);
    }
}

// ---- IL2CPP's field default value lookup (0x7000d9130c, tools/patches.py replace_fn): the entry of the metadata's
// field default value table (12 bytes: field index, type, data) for a FieldInfo - which IL2CPP finds by going through
// the whole table, one entry at a time, on every call. In TWEWY's scene loads that loop was the game thread's
// hottest code (perf on the box, 2026-11-29: a third of the samples in its busiest quarter seconds - the loading
// hitches). Here a hash of the table (read once: the metadata never changes) answers it. The field's index as the
// game works it out: (field - its class's fields) / sizeof(FieldInfo) 40, plus the class's (a generic instance's
// definition's) first field index (typeDefinition @0x58 -> fieldStart @0x30).
#define FDV_HASH (1 << 19)
static struct { int32_t key; uint64_t entry; } *g_fdv;
static uint64_t g_fdv_table, g_fdv_end;
static pthread_once_t g_fdv_once = PTHREAD_ONCE_INIT;
static void fdv_build(void) {
    uint64_t base = MAIN_BASE + 0x29e48f0;  // (the metadata globals: +32 the metadata, +40 its header)
    uint64_t meta = *(uint64_t *)(uintptr_t)(base + 32), hdr = *(uint64_t *)(uintptr_t)(base + 40);
    int64_t off = *(int32_t *)(uintptr_t)(hdr + 64), n = *(int32_t *)(uintptr_t)(hdr + 68);
    g_fdv_table = meta + off, g_fdv_end = g_fdv_table + n * 12;
    g_fdv = calloc(FDV_HASH, sizeof *g_fdv);
    int64_t count = 0;
    for (uint64_t e = g_fdv_table; e < g_fdv_end; e += 12) {
        int32_t k = *(int32_t *)(uintptr_t)e;
        uint32_t h = ((uint32_t)k * 2654435761u) & (FDV_HASH - 1);
        while (g_fdv[h].entry && g_fdv[h].key != k) h = (h + 1) & (FDV_HASH - 1);
        if (!g_fdv[h].entry) g_fdv[h].key = k, g_fdv[h].entry = e, count++;  // (the first, as the loop finds)
        if (count >= FDV_HASH - 1) break;
    }
    LOG("[twewy] field default values: %lld entries indexed\n", (long long)count);
}
TWEWY_HOOK void twewy_field_default_value(Cpu *c) {
    pthread_once(&g_fdv_once, fdv_build);
    uint64_t field = c->x[0];
    uint64_t klass = *(uint64_t *)(uintptr_t)(field + 0x10), fields = *(uint64_t *)(uintptr_t)(klass + 0x68);
    uint64_t type = *(uint64_t *)(uintptr_t)(klass + 0x20);
    if ((*(uint32_t *)(uintptr_t)(type + 8) & 0xff0000) == 0x150000) {  // (a generic instance: its definition's)
        Cpu sv = *c;
        c->x[0] = *(uint64_t *)(uintptr_t)(klass + 0x50);
        guest_call(c, MAIN_BASE + 0xdcf814);
        klass = c->x[0];
        *c = sv;
    }
    int64_t idx = (int64_t)(field - fields) / 40 + *(int32_t *)(uintptr_t)(*(uint64_t *)(uintptr_t)(klass + 0x58) + 0x30);
    uint32_t h = ((uint32_t)(int32_t)idx * 2654435761u) & (FDV_HASH - 1);
    while (g_fdv[h].entry) {
        if (g_fdv[h].key == (int32_t)idx) { c->x[0] = g_fdv[h].entry; return; }
        h = (h + 1) & (FDV_HASH - 1);
    }
    for (uint64_t e = g_fdv_table; e < g_fdv_end; e += 12)  // (not hashed - a full table: the old way)
        if (*(int32_t *)(uintptr_t)e == (int32_t)idx) { c->x[0] = e; return; }
    LOG("[twewy] field default value: none for field index %lld\n", (long long)idx);
    c->x[0] = 0;
}

// ---- gamepad menu navigation: the buttons on screen (SpriteButton.Update, tools/patches.py wrap_fn)
// SpriteButton: mButtonRect (Rect: x, y, w, h floats) @0x38.
#define MAX_BUTTONS 192
typedef struct { uint64_t obj; float x, y, w, h; uint64_t frame; bool visible, prefer, nodefault, rect; const char *name; uint64_t born; } TwButton;
static TwButton g_buttons[MAX_BUTTONS];
static int g_nbuttons;
static pthread_mutex_t g_button_lock = PTHREAD_MUTEX_INITIALIZER;
// Each button's GameObject name (UnityEngine.Object.get_name on the component), asked once per object on the game's
// thread: what the button is (the title's "Continue", a dialog's "Cancel") for the default highlight.
#define NAME_CACHE 512  // (a results screen alone has ~75 buttons, two names each: 128 went round under them)
// (keyed by the object AND who it is - its class @0 and native object, UnityEngine.Object.m_CachedPtr @0x10: an address
// the game freed and reused is another object. Keyed by address alone, the battle results' OK sprite took the name of a
// cat NPC that had lived there - "NPCza_" - and was hidden from A as an NPC: RESULTS stuck, no button worked,
// 2026-12-04)
// (+ when it was last asked for, seen: an entry not asked for in 10 frames is asked again - an object at an address
// a button had is a new one, whatever its class and native pointer say; the second stuck RESULTS the same evening:
// ButtonCollider_UI_Result ... / NPCza_Tiger)
static struct { uint64_t obj, klass, cptr, seen; char name[120]; } g_names[NAME_CACHE];
static int g_names_next;
extern uint64_t renderer_present_count(void);
static uint64_t obj_word(uint64_t a) { return a >= GUEST_LO && a + 8 <= GUEST_HI ? *(uint64_t *)(uintptr_t)a : 0; }
static const char *button_name(Cpu *c, uint64_t obj) {
    uint64_t klass = obj_word(obj), cptr = obj_word(obj + 0x10), f = renderer_present_count();
    int k = -1;
    for (int i = 0; i < NAME_CACHE; i++)
        if (g_names[i].obj == obj) {
            if (g_names[i].klass == klass && g_names[i].cptr == cptr && f - g_names[i].seen <= 10) {
                g_names[i].seen = f;
                return g_names[i].name;
            }
            k = i;  // (stale: another object at this address now - asked again in the same entry)
            break;
        }
    if (k < 0) k = g_names_next++ % NAME_CACHE;
    g_names[k].obj = obj, g_names[k].klass = klass, g_names[k].cptr = cptr, g_names[k].seen = f;
    g_names[k].name[0] = 0;
    Cpu saved = *c;
    c->x[0] = obj, c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0xCFD318);  // UnityEngine.Object.get_name
    uint64_t str = c->x[0];
    *c = saved;
    if (str >= GUEST_LO && str < GUEST_HI) {  // System.String: length @0x10, UTF-16 @0x14
        int32_t n = *(int32_t *)(uintptr_t)(str + 0x10);
        const uint16_t *u = (const uint16_t *)(uintptr_t)(str + 0x14);
        int j = 0;
        for (int i = 0; i < n && j < 119; i++) g_names[k].name[j++] = u[i] < 128 ? (char)u[i] : '?';
        g_names[k].name[j] = 0;
    }
    return g_names[k].name;
}
// a name a button slot kept (a pointer into g_names) still that object's: its entry not handed to another object since,
// nor the object at that address another one now
static bool name_still_ok(const char *name, uint64_t obj) {
    if (!name) return false;
    if (name < (const char *)g_names || name >= (const char *)g_names + sizeof g_names) return true;
    size_t k = (size_t)(name - (const char *)g_names) / sizeof g_names[0];
    uint64_t f = renderer_present_count();
    if (!(g_names[k].obj == obj && g_names[k].klass == obj_word(obj) && g_names[k].cptr == obj_word(obj + 0x10) &&
          f - g_names[k].seen <= 10)) return false;
    g_names[k].seen = f;
    return true;
}
static void touch_rect(const TwButton *b, float out[4]);
// The partner's fusion card game (CardGameWithShiki / Beat / Joshua, after R3's sync special): the cards (Siki1Card,
// Beat1Card, Yosh1Card prefabs) are SpriteButtons the game takes by touch. CardGame.CardGameUpdate (tools/patches.py
// wrap_fn) runs each frame of it: while its mSpecialBattleState @0x10 is PLAYING (4), the cards are the targets of a
// box the d-pad / stick moves and A taps (2026-12-01: no way to tell which card was being chosen).
static uint64_t g_card_obj, g_card_frame, g_card_sel_obj;
static int g_card_state = -1;
static float g_card_box[4];
static uint64_t g_card_box_frame;
// READY (2) .. PLAYING (4): Shiki's game (CardGameWithShiki.Update runs its own mStateFunc table) never sets PLAYING - its
// whole game is READY (2026-12-02: no box on the cards). The cards on screen (g_card_cards_frame) decide what the pad does.
static uint64_t g_card_cards_frame;
static bool card_live(uint64_t f) { return f - g_card_frame <= 5 && g_card_state >= 2 && g_card_state <= 4; }
static bool cards_up(uint64_t f) { return card_live(f) && f - g_card_cards_frame <= 5; }
TWEWY_HOOK void twewy_cardgame_update(Cpu *c) {
    uint64_t o = c->x[0];
    if (o < GUEST_LO || o >= GUEST_HI || (o & 7)) return;
    int st = *(int32_t *)(uintptr_t)(o + 0x10);
    uint64_t f = renderer_present_count();
    if (st != g_card_state || f - g_card_frame > 30) LOG("[twewy] card game: state %d (frame %llu)\n", st, (unsigned long long)f);
    g_card_obj = o, g_card_state = st, g_card_frame = f;
}
TWEWY_HOOK void twewy_button_update(Cpu *c) {
    uint64_t obj = c->x[0], f = renderer_present_count();
    // its screen rectangle: SpriteButton.GetButtonRect() (private; from the collider and camera), called here on the
    // game's thread; a Rect comes back in s0-s3. The registers are put back for the Update that follows.
    Cpu saved = *c;
    c->x[0] = obj;
    guest_call(c, MAIN_BASE + 0x6EDF34);
    float r[4];
    for (int i = 0; i < 4; i++) { uint32_t b = (uint32_t)c->v[i]; memcpy(&r[i], &b, 4); }
    c->x[0] = obj;  // and whether it takes touches now: SpriteButton.get_ButtonColliderEnable (greyed-out ones don't)
    guest_call(c, MAIN_BASE + 0x6ED1D0);
    bool enabled = (c->x[0] & 1) != 0;
    *c = saved;
    pthread_mutex_lock(&g_button_lock);
    int slot = -1;
    for (int i = 0; i < g_nbuttons; i++) {
        if (g_buttons[i].obj == obj) { slot = i; break; }
        if (f - g_buttons[i].frame > 2 && slot < 0) slot = i;  // (a button not seen for 2 frames: gone)
    }
    if (slot < 0 && g_nbuttons < MAX_BUTTONS) slot = g_nbuttons++;
    // the button's name (asked once per object, + its sprite's): on the title the default is the rightmost, CONTINUE,
    // not NEW GAME (which asks to delete the save) - with no save CONTINUE is greyed out (not enabled: not visible)
    const char *name = slot >= 0 && g_buttons[slot].obj == obj && f - g_buttons[slot].frame <= 10 &&
                       name_still_ok(g_buttons[slot].name, obj) ? g_buttons[slot].name : NULL;
    if (!name && slot >= 0) {
        pthread_mutex_unlock(&g_button_lock);
        name = button_name(c, obj);
        uint64_t ps = *(uint64_t *)(uintptr_t)(obj + 0x18);
        if (ps >= GUEST_LO && ps < GUEST_HI) {  // + its sprite's name (the GameObject's is a generic collider's)
            const char *sn = button_name(c, ps);
            {   // (test only) TWEWY_TEST_STALE_NAME=1: every UI button's sprite named like a cat NPC - the stale name that
                // hid the RESULTS OK twice on 2026-12-04; A must still get to it (the filters below read its own name)
                static int ts = -1;
                if (ts < 0) ts = getenv("TWEWY_TEST_STALE_NAME") != NULL;
                if (ts && strstr(name, "ButtonCollider_UI_")) sn = "NPCza_Cat(Clone)(Clone)";
            }
            for (int i = 0; i < NAME_CACHE; i++)
                if (g_names[i].obj == obj && !strstr(g_names[i].name, " / ")) {  // (once: a kept entry has it already)
                    size_t l = strlen(g_names[i].name);
                    snprintf(g_names[i].name + l, sizeof g_names[i].name - l, " / %s", sn);
                    name = g_names[i].name;
                }
        }
        pthread_mutex_lock(&g_button_lock);
    }
    // never the default: the title's operation-manual buttons (UI_OperationManual: they open the TIPS pages - at the title's
    // press-a-button prompt the only buttons, and A opened the TIPS again and again instead of starting); the d-pad still gets there
    bool prefer = name && strstr(name, "UITitle");  // (the title: rightmost = CONTINUE)
    bool nodefault = name && strstr(name, "OperationManual");
    // (nor the phone menu's level bar at its bottom - LVG: the lowest, so the default, and A on it changed Neku's level)
    if (name && strstr(name, "UI_Top") && 360 - r[1] * 0.75f > 600) nodefault = true;
    // shown: its sprite (mParentSprite @0x18, a SpriteRoot) not hidden (mIsHidden @0x198) nor transparent (ColorData.a
    // @0x68), and not a full-screen catcher (UI units: 1706x960 world = the 1280x720 touch screen at 0.75)
    uint64_t spr = *(uint64_t *)(uintptr_t)(obj + 0x18);
    bool visible = enabled && spr && !*(uint8_t *)(uintptr_t)(spr + 0x198) && *(float *)(uintptr_t)(spr + 0x68) > 0.05f &&
                   r[2] > 4 && r[3] > 4 && r[2] < 1600 && r[3] < 900;
    if (visible) {  // on screen (touch coordinates): a button of another camera (the comic stage's) lands far off it
        float t[4];
        TwButton tmp = {obj, r[0], r[1], r[2], r[3], f, true};
        touch_rect(&tmp, t);
        float cx = t[0] + t[2] / 2, cy = t[1] + t[3] / 2;
        // (the fusion card game's cards: their rectangles come through another camera - placed by twewy_filter_buttons)
        visible = (cx >= 0 && cx < 1280 && cy >= 0 && cy < 720) || (name && strstr(name, "1Card(Clone)"));
    }
    // never a menu entry: the field's own colliders - the NPCs' (NPCza_*: talking is A by the talk bubble, twewy_talk_*)
    // the field HUD's (UI_Field) and the partner's. Between areas the field is not free, and the menu layer boxed one of them: a big
    // yellow rectangle for a moment at every area change (2026-11-29).
    // + the partner's (SHIKI_Field: the box seen at area changes was hers; JOSHUA_ / BEAT_Field alike): any *_Field collider
    if (name && strstr(name, "ButtonCollider_") && (strstr(name, "ButtonCollider_NPC") || strstr(name, "_Field(Clone)")))
        visible = false;
    // nor the people themselves: a character's touch collider (TouchPrefab, on NPCs and on the battle results' portraits) and
    // the NPC / Noise sprites (NPCza_*), nor the partner's battle card (Siki1Card...): the menu layer boxed them in yellow
    // between scenes, and on a battle's results it took A for a tap on a portrait - the OK never came and A did nothing
    // (2026-12-01): with none of them A goes to the game (its Fire1 moves the results on, as a controller does)
    // (a ButtonCollider_ is judged by its own name, before the " / " and its sprite's: a UI_ collider - the RESULTS OK - is
    // never hidden by what its sprite is called; a stale sprite name hid it twice, 2026-12-04)
    char own[120] = "";
    if (name) {
        snprintf(own, sizeof own, "%s", name);
        char *sl = !strncmp(own, "ButtonCollider_", 15) ? strstr(own, " / ") : NULL;
        if (sl) *sl = 0;
    }
    if (name && (strstr(own, "TouchPrefab") || strstr(own, "NPCza_") || (strstr(name, "1Card(Clone)") && !card_live(f))))
        visible = false;
    // nor the party's own field sprites (SHIKI(Clone)..., by name: a sprite's collider, no ButtonCollider_ prefix): between
    // areas, before the field is free, the menu layer boxed Shiki and an A press tapped her (2026-12-01)
    static const char *const party[] = {"NEKU(Clone)", "SHIKI(Clone)", "JOSHUA(Clone)", "BEAT(Clone)", "RHYME(Clone)"};
    // + their ButtonCollider_ twins (ButtonCollider_SHIKI(Clone)(Clone), 1085,109 162x162, invisible): on a Week 2 battle's
    // results the menu layer boxed it and A tapped it, so the OK never came (2026-12-02)
    for (size_t k = 0; name && k < sizeof party / sizeof *party; k++)
        if (!strncmp(name, party[k], strlen(party[k])) ||
            (!strncmp(name, "ButtonCollider_", 15) && !strncmp(name + 15, party[k], strlen(party[k]))))
            visible = false;
    if (name && !strncmp(name, "Fld_", 4)) visible = false;  // (field objects - Fld_Which, the area-exit mark: boxed after area changes)
    // nor a battle pin's icon (ButtonCollider_BtlPsy_*: the pins are buttons X Y B A L1 R1; as a battle ends the menu layer
    // boxed one for a moment before the results, 2026-12-02)
    if (name && strstr(name, "BtlPsy_")) visible = false;
    if (slot >= 0) {
        // (born: when it last became shown - a popup's buttons exist hidden from the screen's start)
        uint64_t born = g_buttons[slot].obj == obj && g_buttons[slot].born && g_buttons[slot].visible && visible ? g_buttons[slot].born : f;
        g_buttons[slot] = (TwButton){obj, r[0], r[1], r[2], r[3], f, visible, prefer, nodefault, false, name, born};
    }
    pthread_mutex_unlock(&g_button_lock);
    static int log = -1;
    if (log < 0) log = getenv("TWEWY_LOG_BUTTONS") != NULL;
    static uint64_t last;
    if (log && f / 120 != last) {  // (debug) the live buttons every 120 frames
        last = f / 120;
        pthread_mutex_lock(&g_button_lock);
        int nrect = 0;
        for (int i = 0; i < g_nbuttons; i++)
            if (g_buttons[i].rect) {
                nrect++;
                LOG("[twewy] rect entry %d: %.0f,%.0f %.0fx%.0f age %lld %s\n", i, g_buttons[i].x, g_buttons[i].y, g_buttons[i].w,
                    g_buttons[i].h, (long long)(f - g_buttons[i].frame), g_buttons[i].visible ? "shown" : "hidden");
            }
        LOG("[twewy] buttons: %d slots, %d rect entries\n", g_nbuttons, nrect);
        for (int i = 0; i < g_nbuttons; i++)
            if (f - g_buttons[i].frame <= 2 && !g_buttons[i].rect)  // (touch rectangles have no object to name)
            {
                uint64_t spr = *(uint64_t *)(uintptr_t)(g_buttons[i].obj + 0x18);
                const float *col = spr ? (const float *)(uintptr_t)(spr + 0x5c) : NULL;
                LOG("[twewy] button %llx \"%s\" rect %.0f,%.0f %.0fx%.0f %s colour %.2f %.2f %.2f %.2f (frame %llu)\n",
                    (unsigned long long)g_buttons[i].obj, button_name(c, g_buttons[i].obj), g_buttons[i].x, g_buttons[i].y,
                    g_buttons[i].w, g_buttons[i].h, g_buttons[i].visible ? "shown" : "hidden", col ? col[0] : -1.0,
                    col ? col[1] : -1.0, col ? col[2] : -1.0, col ? col[3] : -1.0, (unsigned long long)f);
            }
        pthread_mutex_unlock(&g_button_lock);
    }
}

// ---- the navigation state (twewy_filter_buttons runs in the game's controller read: runtime/hle/input.c)
// Touch-screen coordinates of a button: UI world (centre origin, y up) * 0.75 -> 1280x720 (y down).
static void touch_rect(const TwButton *b, float out[4]) {  // left, top, width, height
    if (b->rect) { out[0] = b->x, out[1] = b->y, out[2] = b->w, out[3] = b->h; return; }  // (already the screen's)
    out[2] = b->w * 0.75f, out[3] = b->h * 0.75f;
    out[0] = 640 + b->x * 0.75f - out[2] / 2, out[1] = 360 - b->y * 0.75f - out[3] / 2;
}
// A menu's touch rectangle (twewy_touch_rect) as a target of the menu layer, as the SpriteButtons: on the screen (the
// touch position's space - 960x640 - to touch coordinates: * 1.125, + 83.1 / - 17.5, measured on the title's NEW GAME
// and CONTINUE), unless it is a whole-screen catcher (a third of the screen and more) or tiny.
static void screen_target(const TwButton *tb);
static void rect_target(const float r[4], uint64_t f) {
    // (an eighth of the screen and more: a whole list's or panel's area - the Pins menu's stockpile, its detail panel -
    // a target that covers the real ones)
    if (!(r[2] > 8 && r[3] > 8 && r[2] * r[3] < 960.0f * 640.0f / 8)) return;
    float sw = r[2] * 1.125f, sh = r[3] * 1.125f;
    TwButton tb = {0xF000000000000000ull ^ ((uint64_t)(uint32_t)(int32_t)r[0] << 32) ^ ((uint64_t)(uint32_t)(int32_t)r[1] << 16) ^
                   (uint64_t)(uint32_t)(int32_t)(r[2] * 7 + r[3]),
                   r[0] * 1.125f + 83.1f, r[1] * 1.125f - 17.5f, sw, sh, f, true, false, false, true, "touch rect"};
    // (a wide bar along the bottom - the phone menu's LVG level slider, a list's page bar - is never the default: A on it
    // changed Neku's level)
    if (sw > 400 && tb.y + sh / 2 > 600) tb.nodefault = true;
    screen_target(&tb);
}
// A target already in touch coordinates (a touch rect's, the Pins menu's deck slots): into the button table
static void screen_target(const TwButton *in) {
    TwButton tb = *in;
    uint64_t f = tb.frame;
    float sw = tb.w, sh = tb.h;
    float cx = tb.x + sw / 2, cy = tb.y + sh / 2;
    if (cx < 0 || cx >= 1280 || cy < 0 || cy >= 720) return;
    pthread_mutex_lock(&g_button_lock);
    int bs = -1;
    for (int i = 0; i < g_nbuttons; i++) {
        if (g_buttons[i].obj == tb.obj) { bs = i; break; }
        if (f - g_buttons[i].frame > 2 && bs < 0) bs = i;
    }
    if (bs < 0 && g_nbuttons < MAX_BUTTONS) bs = g_nbuttons++;
    if (bs >= 0) {
        tb.born = g_buttons[bs].obj == tb.obj && g_buttons[bs].born ? g_buttons[bs].born : f;
        g_buttons[bs] = tb;
    }
    pthread_mutex_unlock(&g_button_lock);
}
// ---- the Pins menu (UIBadgeLayout.Update, tools/patches.py wrap_fn): pins are equipped by dragging one from the
// stockpile onto a deck slot (back to the stockpile: off; onto the bin: sold) - by touch or the TV mode's Joy-Con
// pointer only. Here: the d-pad walks the stockpile's cells (its touch rects) and the deck slots (no rects of their
// own: targets added here), A on a pin picks it up - a finger held on it until the game has caught it, then drawn to
// wherever the highlight goes - and A again puts it down there; B while carrying takes it back. The game's own
// floating pin follows the finger. The right stick scrolls the stockpile (the game's JoyUp/JoyDown), R its tabs.
static uint64_t g_badge_frame;   // the presented frame UIBadgeLayout.Update last ran in
static uint64_t g_badge_since;   // (the frame it opened)
static int g_badge_open = 6;     // (the deck slots open)
static bool g_badge_sub;         // one of its windows up (deck choice / sell / error / sort / help): plain menu
static bool g_badge_catch;       // the game holds a pin under the finger (mItemOnDrugging @0x40 / mSetBoxOnDrugging @0x79)
static const char g_deck_slot_name[] = "deck slot";
// the deck's six slots: setbadgeposx @0x4D0 (int[6]) / setbadgeposy @0x4D8, their left / top in the touch rects' space
// (130 + 116 k, 88: slots 116 wide) - centres at 296 + 130.5 k, 147 on the touch screen, as measured on the box
static float g_deck_slot_x[6] = {296, 427, 556, 684, 813, 944}, g_deck_slot_y = 147;
static const float g_deck_slot_size = 116;
// BUG-007 (2026-12-07): the stockpile's scroll - the game's own Joy-Con glide in itemlistfunc (mIsJoyFlick @0x460 runs it,
// mJoyFlickDistance @0x454 the distance left: + up, - down; JoyUp/JoyDown add a page, 360 = 3 rows of 120). Its position
// is mItemListTop (a static: UIBadgeLayout's static fields @klass+0xA0, +0), 0 at the top, the last row shown at
// MB_GetLstMax(Mb_Work @0x420) / 4 rows x 120 - 360. Read each frame by twewy_badge_update; the d-pad past the list's
// top / bottom row asks it for one row (g_badge_scroll_req) and the highlight holds its cell while the list glides.
static float g_badge_top, g_badge_top_max;
static uint64_t g_badge_glide_f;         // (the last frame a glide ran: the right stick's page or the d-pad's row)
static volatile int g_badge_scroll_req;  // (+1 a row down, -1 a row up - twewy_filter_buttons)
static uint64_t g_pins_frame;            // (the frame UIBadgeLayout.Update last ran: the Items menu shares the rest)
static bool badge_glide(uint64_t f) { return g_badge_glide_f && f - g_badge_glide_f <= 12; }
// While it glides the highlight holds its place: each cell is a target twice - its touch rect (by position: stays) and its
// pin's SpriteButton (by object: moves with the pin) - and the highlight on the SpriteButton rode the list (2026-12-07
// test: 2 of 6 d-pad scrolls). From a glide's start until it has settled the highlight is the stockpile cell nearest
// the place it held (nav_pick), whichever target that is.
static float g_nav_x, g_nav_y;  // (where the highlight last was - defined with the menu layer below)
static volatile bool g_glide_hold;
static volatile float g_glide_ax, g_glide_ay;
static int glide_log(void) {  // (TWEWY_LOG_GLIDE=1: the glide and the hold, frame by frame)
    static int v = -1;
    if (v < 0) v = getenv("TWEWY_LOG_GLIDE") != NULL;
    return v;
}
static bool stock_place(float x, float y) { return x > 650 && x < 1180 && y > 220 && y < 650; }  // (badge_pickable's list)
TWEWY_HOOK void twewy_badge_update(Cpu *c) {
    uint64_t o = c->x[0];
    if (o < GUEST_LO || o >= GUEST_HI) return;
    uint64_t f = renderer_present_count();
    const uint8_t *p = (const uint8_t *)(uintptr_t)o;
    bool sub = p[0x1A] || p[0x1B] || p[0x1C] || p[0x1D] || p[0x1E];
    bool cat = p[0x40] || p[0x79];
    static int log = -1;
    if (log < 0) log = getenv("TWEWY_LOG_BADGE") != NULL;
    if (log && (f - g_badge_frame > 2 || sub != g_badge_sub || cat != g_badge_catch)) {
        LOG("[twewy] pins menu: main %d deck-choice %d sell %d err %d sort %d help %d | dragging item %d catch %d setbox %d "
            "| list y %.1f (frame %llu)\n", p[0x18], p[0x1A], p[0x1B], p[0x1C], p[0x1D], p[0x1E], p[0x40], p[0x41], p[0x79],
            *(const float *)(p + 0x68), (unsigned long long)f);
        uint64_t ax = *(const uint64_t *)(p + 0x4D0), ic = *(const uint64_t *)(p + 0x70);
        if (ax >= GUEST_LO && ax < GUEST_HI) {
            const int32_t *x = (const int32_t *)(uintptr_t)(ax + 0x20);
            LOG("[twewy] pins menu: setbadgepos x %d %d %d %d %d %d y %d\n", x[0], x[1], x[2], x[3], x[4], x[5],
                *(const int32_t *)(p + 0x4D8 + 0));
        }
        if (ic >= GUEST_LO && ic < GUEST_HI) {
            const uint16_t *v = (const uint16_t *)(uintptr_t)(ic + 0x20);
            LOG("[twewy] pins menu: icons %u %u %u %u  %u %u %u %u  %u %u %u %u  %u %u %u %u\n", v[0], v[1], v[2], v[3], v[4],
                v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13], v[14], v[15]);
        }
    }
    if (f - g_badge_frame > 2) g_badge_since = f;
    if (f - g_pins_frame > 2) g_badge_scroll_req = 0, g_glide_hold = false;  // (BUG-007: a new Pins screen - nothing left over)
    g_pins_frame = f;
    g_badge_frame = f, g_badge_sub = sub, g_badge_catch = cat;
    {   // BUG-007: the list's position and last position, and the d-pad's row scroll (the glide runs in the original
        // Update right after this hook)
        uint64_t ti = *(const uint64_t *)(uintptr_t)(MAIN_BASE + 0x2955B08);  // (UIBadgeLayout_TypeInfo)
        uint64_t kl = ti >= GUEST_LO && ti < GUEST_HI ? *(const uint64_t *)(uintptr_t)ti : 0;
        uint64_t st = kl >= GUEST_LO && kl < GUEST_HI ? *(const uint64_t *)(uintptr_t)(kl + 0xA0) : 0;
        uint64_t mb = *(const uint64_t *)(p + 0x420);
        if (st >= GUEST_LO && st < GUEST_HI && mb >= GUEST_LO && mb < GUEST_HI) {
            Cpu saved = *c;
            c->x[0] = mb, c->x[1] = 0;
            guest_call(c, MAIN_BASE + 0x1E87EC);  // UIBadgeLayout.MBWORK.MB_GetLstMax: the list's cells (12 at least)
            int cells = (int)(int16_t)c->x[0];
            *c = saved;
            g_badge_top = *(const float *)(uintptr_t)st;
            g_badge_top_max = (float)(cells / 4) * 120.0f - 360.0f;
        }
        uint8_t *w = (uint8_t *)(uintptr_t)o;
        int req = g_badge_scroll_req;
        if (req && (sub || cat)) g_badge_scroll_req = 0;
        else if (req && !w[0x460] && !w[0x64]) {  // (after a glide already running; never during a finger drag of the list)
            g_badge_scroll_req = 0;
            *(float *)(w + 0x454) = req > 0 ? -120.0f : 120.0f;  // (one row)
            *(float *)(w + 0x45C) = 1.0f;                       // (mJoyFlickSpeedRate: the stick's first second)
            w[0x460] = 1;
        }
        if (glide_log() && (w[0x460] || g_glide_hold || g_badge_scroll_req))
            LOG("[twewy] glide: frame %llu hook flick %d dist %.1f top %.1f req %d hold %d\n", (unsigned long long)f, w[0x460],
                *(const float *)(w + 0x454), g_badge_top, g_badge_scroll_req, (int)g_glide_hold);
        static float last_top = -1e9f;
        bool moving = g_badge_top != last_top;
        last_top = g_badge_top;
        if (w[0x460]) {
            if (!g_glide_hold && !badge_glide(f) && stock_place(g_nav_x, g_nav_y))  // (the right stick's page: the game
                g_glide_ax = g_nav_x, g_glide_ay = g_nav_y, g_glide_hold = true;    //  started it - hold from here)
            g_badge_glide_f = f;
        } else if (moving && g_glide_hold) g_badge_glide_f = f;  // (the flick is done but the list still springs back onto
        // the row - 15 px past it, back at 4 px a frame; crossing a row there re-deals the cells' SpriteButtons, so the
        // highlight's place is only final once the list stands still - 2026-12-07 test: up-scrolls ended a row low)
    }
    if (sub) return;
    uint64_t ax = *(const uint64_t *)(p + 0x4D0);
    if (ax >= GUEST_LO && ax < GUEST_HI && *(const uint32_t *)(uintptr_t)(ax + 0x18) >= 6) {
        const int32_t *x = (const int32_t *)(uintptr_t)(ax + 0x20);
        for (int k = 0; k < 6; k++) g_deck_slot_x[k] = (x[k] + 58) * 1.125f + 83.1f;
        g_deck_slot_y = (*(const int32_t *)(p + 0x4D8) + 58) * 1.125f - 17.5f;
    }
    // the slots open (Neku's level opens 3 - 6): ParameterUtility.GetBadgeSlotEquipNum, asked on the game's thread; a
    // locked slot is no target
    Cpu saved = *c;
    guest_call(c, MAIN_BASE + 0x79E5D4);
    int open = (int)(int32_t)c->x[0];
    *c = saved;
    if (open < 2 || open > 6) open = 6;
    static int lo = -1;
    if (log && open != lo) LOG("[twewy] pins menu: %d deck slots open\n", open), lo = open;
    g_badge_open = open;
    bool locked[6];
    for (int k = 0; k < 6; k++) locked[k] = k >= open;
    for (int k = 0; k < 6; k++) {
        if (locked[k]) continue;
        float h = g_deck_slot_size;
        TwButton tb = {0xE000000000000000ull | (uint64_t)k, g_deck_slot_x[k] - h / 2, g_deck_slot_y - h / 2, h, h, f, true, false,
                       false, true, g_deck_slot_name};
        screen_target(&tb);
    }
    if (g_carry && g_bin_frame && g_bin_frame >= g_badge_since) {  // (the bin, while a pin is carried: never a default)
        TwButton tb = {0xE000000000000010ull, g_bin_r[0] * 1.125f + 83.1f, g_bin_r[1] * 1.125f - 17.5f, g_bin_r[2] * 1.125f,
                       g_bin_r[3] * 1.125f, f, true, false, true, true, g_bin_name};
        screen_target(&tb);
        g_bin_tf = f;
    }
}
// The Items menu (UIButtonLayout.Update, tools/patches.py wrap_fn): threads are worn the same way - dragged from the list
// onto one of the slots at the top (itemboxposx @0x388, int[], their left edges in the touch rects' space, 108 apart;
// the top at 101, 98 square). Same scheme, same state as the Pins menu (never both open): help @0x4A / error @0x4B
// windows, mItemOnDrugging @0x90 / mSetBoxOnDrugging @0xC8.
TWEWY_HOOK void twewy_items_update(Cpu *c) {
    uint64_t o = c->x[0];
    if (o < GUEST_LO || o >= GUEST_HI) return;
    uint64_t f = renderer_present_count();
    const uint8_t *p = (const uint8_t *)(uintptr_t)o;
    bool sub = p[0x4A] || p[0x4B];
    bool cat = p[0x90] || p[0xC8];
    static int log = -1;
    if (log < 0) log = getenv("TWEWY_LOG_BADGE") != NULL;
    uint64_t ax = *(const uint64_t *)(p + 0x388);
    int n = 0;
    if (ax >= GUEST_LO && ax < GUEST_HI) {
        n = (int)*(const uint32_t *)(uintptr_t)(ax + 0x18);
        if (n > 6) n = 6;
        const int32_t *x = (const int32_t *)(uintptr_t)(ax + 0x20);
        for (int k = 0; k < n; k++) g_deck_slot_x[k] = (x[k] + 49) * 1.125f + 83.1f;
        while (n > 0 && g_deck_slot_x[n - 1] > 1180) n--;  // (a fifth past the panel: not shown)
        g_deck_slot_y = (101 + 49) * 1.125f - 17.5f;
        if (log && f - g_badge_frame > 2)
            LOG("[twewy] items menu: %d slots, x %d %d %d %d (sub %d)\n", n, n > 0 ? x[0] : -1, n > 1 ? x[1] : -1, n > 2 ? x[2] : -1,
                n > 3 ? x[3] : -1, sub);
    }
    if (log && cat != g_badge_catch) LOG("[twewy] items menu: %s\n", cat ? "item caught" : "let go");
    if (f - g_badge_frame > 2) g_badge_since = f;
    g_badge_frame = f, g_badge_sub = sub, g_badge_catch = cat, g_badge_open = n;
    if (sub) return;
    for (int k = 0; k < n; k++) {
        float h = 110;
        TwButton tb = {0xE000000000000000ull | (uint64_t)k, g_deck_slot_x[k] - h / 2, g_deck_slot_y - h / 2, h, h, f, true, false,
                       false, true, g_deck_slot_name};
        screen_target(&tb);
    }
}
static bool badge_live(uint64_t f) { return f - g_badge_frame <= 2 && !g_badge_sub; }
static bool pins_live(uint64_t f) { return badge_live(f) && f - g_pins_frame <= 2; }  // (the Pins menu itself, not Items)
// a target on an open deck slot - its own (an empty slot) or the equipped pin's SpriteButton there (which hides it)
static bool badge_slot(const TwButton *b) {
    if (b->name == g_deck_slot_name) return true;
    float r[4];
    touch_rect(b, r);
    float cx = r[0] + r[2] / 2, cy = r[1] + r[3] / 2;
    for (int k = 0; k < g_badge_open && k < 6; k++)
        if (fabsf(cx - g_deck_slot_x[k]) < 50 && fabsf(cy - g_deck_slot_y) < 50) return true;
    return false;
}
// a stockpile cell (a touch rect inside the list: 108x133 at 668.. / 228..) or a deck slot: what A picks up
static bool badge_pickable(const TwButton *b) {  // (the cells are SpriteButtons - their touch rects are doubles)
    if (badge_slot(b)) return true;
    float r[4];
    touch_rect(b, r);
    float cx = r[0] + r[2] / 2, cy = r[1] + r[3] / 2;
    return r[2] < 140 && r[3] < 160 && cx > 650 && cx < 1180 && cy > 220 && cy < 650;
}
// The shop (UIShopLayout.Update, tools/patches.py wrap_fn): an item is bought by dragging it onto the register (its touch
// rect from cartbuttonfuncanddraw, the return address 0x2e0120). A on an item selects it (the tap: its details); A on the
// item already selected carries it to the register (the carry below, drawn there by itself) - the game then asks how many.
static uint64_t g_shop_frame;    // the presented frame UIShopLayout.Update last ran in
static bool g_shop_catch;        // (mItemCatch @0x91: the game holds an item under the finger)
static uint64_t g_shop_sel;      // (the item A last selected)
TWEWY_HOOK void twewy_shop_update(Cpu *c) {
    uint64_t o = c->x[0];
    if (o < GUEST_LO || o >= GUEST_HI) return;
    uint64_t f = renderer_present_count();
    bool cat = *(const uint8_t *)(uintptr_t)(o + 0x91);
    if (f - g_shop_frame > 2) g_shop_sel = 0, LOG("[twewy] shop: open\n");
    if (cat != g_shop_catch && getenv("TWEWY_LOG_BADGE")) LOG("[twewy] shop: item %s\n", cat ? "caught" : "let go");
    g_shop_frame = f, g_shop_catch = cat;
}
static bool shop_live(uint64_t f) { return f - g_shop_frame <= 2; }
static bool g_carry_auto;        // (the carry goes to g_carry_dx/dy by itself, put down on arrival: the shop's register)
static float g_carry_dx, g_carry_dy;
static int g_carry;              // 0: none; (declared above for the bin)
static bool carry_target(const TwButton *b);  // (where a carried pin / thread can be put: below) 1: the finger pressed on the pin (the game catching it); 2: carried; 3: put down
static int g_carry_t, g_carry_settle;
static bool g_carry_back;        // (B: back where it came from)
// a place to put a carried pin / thread down: a slot or the list's cells, or the Pins menu's bin (its touch rect, top right)
static bool carry_target(const TwButton *b) {
    if (badge_pickable(b)) return true;
    if (b->name == g_bin_name) return true;
    float r[4];
    touch_rect(b, r);
    float cx = r[0] + r[2] / 2, cy = r[1] + r[3] / 2;
    bool bin = cx > 1000 && cx < 1180 && cy > 60 && cy < 230 && r[2] > 100;
    if (bin && renderer_present_count() - g_bin_tf <= 2) return false;  // (the Pins menu's bin target stands for it)
    return bin;
}
static float g_carry_x, g_carry_y, g_carry_sx, g_carry_sy;
static uint64_t g_nav_obj;              // the highlighted button
static float g_nav_x = 640, g_nav_y = 360;  // where the highlight last was (touch coordinates)
static int g_tap_left;                  // frames the current tap still holds the finger down
static int g_esc_burst;                 // (the battle pause: frames of escape taps left)
static uint64_t g_prev_b;
static uint64_t g_last_frame;
static bool live_(const TwButton *b, uint64_t f) { return b->visible && f - b->frame <= 2; }
// (a touch rect mostly over a live SpriteButton is that button again: the phone menu's tiles are both, 17 px apart,
// and the d-pad stepped from one to the other - the same tile - before moving on)
static bool live(const TwButton *b, uint64_t f) {
    if (!live_(b, f)) return false;
    if (!b->rect || b->name == g_bin_name) return true;  // (the Pins bin target is meant to sit on the game's bin button)
    float a[4];
    touch_rect(b, a);
    for (int i = 0; i < g_nbuttons; i++) {
        const TwButton *o = &g_buttons[i];
        if (o->rect || !live_(o, f)) continue;
        float q[4];
        touch_rect(o, q);
        float ix = fminf(a[0] + a[2], q[0] + q[2]) - fmaxf(a[0], q[0]), iy = fminf(a[1] + a[3], q[1] + q[3]) - fmaxf(a[1], q[1]);
        if (ix > 0 && iy > 0 && ix * iy > 0.5f * fminf(a[2] * a[3], q[2] * q[3])) return false;
    }
    return true;
}
static uint64_t g_nav_seen;  // (the frame the highlighted one was last live)
static uint64_t g_popup_prev;  // (what was highlighted before the popup: the highlight goes back to it after)
static uint64_t g_popup_born;  // (a popup up: when its buttons were shown - the d-pad stays among them; 0: none)
// A highlight the default rule placed (not one the player moved to) may be replaced, for 90 frames, by a better default
// that appears after it: the title's CONTINUE / NEW GAME register a few frames after the small touch rect by the
// settings gear - picked first, kept, and A opened the operation manual, then NEW GAME (2026-12-05).
static bool g_nav_auto;
static uint64_t g_nav_auto_f;
static int nav_default(uint64_t f);
static int nav_pick(uint64_t f) {  // index of the highlighted button (re-picked when it went away), or -1
    int best = -1;
    float best_area = -1e30f;
    int keep = -1;
    // (the Pins bin: the sell window has closed - the highlight goes where the pin was picked up, not to the page arrow
    // the screen's default rule took while the window opened)
    static uint64_t bin_ret_f;  // (the first frame the Pins screen is back: tried for 30 frames while its cells register)
    if (g_bin_return && f - g_badge_frame > 2) g_bin_return = false;  // (the menu was left)
    if (!g_bin_return || !pins_live(f)) bin_ret_f = 0;
    if (g_bin_return && pins_live(f)) {
        if (!bin_ret_f) bin_ret_f = f;
        float bd = 1e30f;
        int bi = -1;
        for (int i = 0; i < g_nbuttons; i++) {
            if (!live(&g_buttons[i], f) || !badge_pickable(&g_buttons[i])) continue;
            float r[4];
            touch_rect(&g_buttons[i], r);
            float dx = r[0] + r[2] / 2 - g_bin_rx, dy = r[1] + r[3] / 2 - g_bin_ry;
            if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, bi = i;
        }
        g_popup_prev = 0, g_popup_born = 0;
        if (bi >= 0 || f - bin_ret_f > 30) g_bin_return = false;
        if (bi >= 0) { g_nav_seen = f; return bi; }
    }
    // (BUG-007: the stockpile gliding - the highlight holds its place: the cell nearest it, until 5 frames after the glide)
    if (g_glide_hold && !badge_live(f)) g_glide_hold = false;
    if (g_glide_hold) {
        float bd = 1e30f;
        int bi = -1;
        for (int i = 0; i < g_nbuttons; i++) {
            if (!live(&g_buttons[i], f) || badge_slot(&g_buttons[i]) || !badge_pickable(&g_buttons[i])) continue;
            float r[4];
            touch_rect(&g_buttons[i], r);
            float dx = r[0] + r[2] / 2 - g_glide_ax, dy = r[1] + r[3] / 2 - g_glide_ay;
            if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, bi = i;
        }
        if (f - g_badge_glide_f > 4) g_glide_hold = false;  // (settled - the moving targets gone stale: this pick is the one)
        if (glide_log()) {
            float r[4] = {0};
            if (bi >= 0) touch_rect(&g_buttons[bi], r);
            LOG("[twewy] glide: frame %llu pick %s %.0f,%.0f (anchor %.0f,%.0f, glide frame %llu)%s\n", (unsigned long long)f,
                bi >= 0 ? (g_buttons[bi].rect ? "rect" : "button") : "-", r[0] + r[2] / 2, r[1] + r[3] / 2, g_glide_ax, g_glide_ay,
                (unsigned long long)g_badge_glide_f, g_glide_hold ? "" : " - settled");
        }
        if (bi >= 0) { g_nav_seen = f; return bi; }
    }
    for (int i = 0; i < g_nbuttons; i++)
        if (g_buttons[i].obj == g_nav_obj && live(&g_buttons[i], f)) { g_nav_seen = f; keep = i; break; }
    // (the Pins menu's first frames: its default was picked before the stockpile's cells were up - the page arrow - and kept)
    if (keep >= 0 && badge_live(f) && f - g_badge_since < 30 && !badge_pickable(&g_buttons[keep])) keep = -1, g_nav_obj = 0;
    // A popup over the screen (the shop's buy question with its CANCEL / OK, an error's OK): big buttons (200+ px wide)
    // born together in the last half second, after the highlighted one - it had stayed on the item under the window.
    // The highlight goes to the popup's default (its lowest, leftmost: CANCEL), once.
    if (keep >= 0) {
        int nnew = 0, pick = -1;
        float pa = -1e30f;
        for (int i = 0; i < g_nbuttons; i++) {
            const TwButton *b = &g_buttons[i];
            if (!live(b, f) || b->nodefault || f - b->born > 30 || b->born <= g_buttons[keep].born + 10) continue;
            float rr[4];
            touch_rect(b, rr);
            if (rr[2] < 200 || rr[3] < 45) continue;  // (a dialog's button: wide - one is enough, the error window's OK)
            nnew++;
            float a = floorf((rr[1] + rr[3] / 2) / 40.0f) * 4000.0f - (rr[0] + rr[2] / 2);
            if (a > pa) pa = a, pick = i;
        }
        if (nnew >= 1 && pick >= 0) {
            LOG("[twewy] menu: a popup (%d new buttons) - the highlight to its default\n", nnew);
            g_popup_born = g_buttons[pick].born, g_popup_prev = g_buttons[keep].obj;
            return pick;
        }
        if (g_popup_born && g_buttons[keep].born + 10 < g_popup_born) g_popup_born = 0;  // (the highlight left it: gone)
        if (g_nav_auto && f - g_nav_auto_f <= 90 && !badge_live(f)) {
            int d = nav_default(f);
            if (d >= 0 && d != keep && g_buttons[d].born > g_buttons[keep].born) {
                LOG("[twewy] menu: a better default arrived - the highlight moves to it\n");
                g_nav_auto_f = f;
                return d;
            }
        }
        return keep;
    }
    if (g_popup_prev) {  // (a popup closed: back to what was highlighted before it, if it is still there)
        uint64_t prev = g_popup_prev;
        g_popup_prev = 0, g_popup_born = 0;
        for (int i = 0; i < g_nbuttons; i++)
            if (g_buttons[i].obj == prev && live(&g_buttons[i], f)) return i;
    }
    // (gone a moment ago - the Pins menu's slot as a pin is put down, a list redrawn: the one nearest to where it was,
    // within 40 px; or nothing yet for those frames)
    if (g_nav_obj && f - g_nav_seen <= 12 && badge_live(f) && f - g_badge_since > 30) {  // (in the Pins menu only: a
        // new screen's highlight is its default, not whatever sits where the last screen's was)
        float bd = 40 * 40;
        for (int i = 0; i < g_nbuttons; i++) {
            if (!live(&g_buttons[i], f)) continue;
            float r[4];
            touch_rect(&g_buttons[i], r);
            float dx = r[0] + r[2] / 2 - g_nav_x, dy = r[1] + r[3] / 2 - g_nav_y;
            if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, best = i;
        }
        if (best >= 0) g_nav_seen = f;
        return best;
    }
    if (badge_live(f)) {  // (the Pins menu: the stockpile's first pin - the lowest was the page arrow, 2026-12-01)
        float bk = 1e30f;
        for (int i = 0; i < g_nbuttons; i++) {
            if (!live(&g_buttons[i], f) || badge_slot(&g_buttons[i]) || !badge_pickable(&g_buttons[i])) continue;
            float q[4];
            touch_rect(&g_buttons[i], q);
            float k = floorf(q[1] / 40) * 4000 + q[0];
            if (k < bk) bk = k, best = i;
        }
        if (best >= 0) return best;
    }
    best = nav_default(f);
    if (best >= 0) g_nav_auto = true, g_nav_auto_f = f;  // (picked, not chosen: a better default may still arrive)
    return best;
}
static int nav_default(uint64_t f) {  // the screen's default button (the rule below), or -1
    int best = -1;
    float best_area = -1e30f;
    for (int i = 0; i < g_nbuttons; i++) {
        if (!live(&g_buttons[i], f)) continue;
        if (g_buttons[i].nodefault) continue;
        // The default: the lowest button - this game puts the screen's action at the bottom (NEXT, a dialog's
        // CANCEL / OK, NEW GAME / CONTINUE, the TIPS arrow), its toggles and extras above (the battle TIPS' mode switch at
        // the top left took every A: Touch / Joy-Con tips flipping) - rows within 40 px level; in a row the leftmost
        // (CANCEL, the safe one). (test) TWEWY_NAV_DEFAULT=right: the rightmost in the row (the title's CONTINUE).
        static int right = -1;
        if (right < 0) right = getenv("TWEWY_NAV_DEFAULT") && !strcmp(getenv("TWEWY_NAV_DEFAULT"), "right");
        float rr[4];
        touch_rect(&g_buttons[i], rr);
        float cy = rr[1] + rr[3] / 2, cx = rr[0] + rr[2] / 2;
        float a = floorf(cy / 40.0f) * 4000.0f + (right || g_buttons[i].prefer ? cx : -cx);
        if (a > best_area) best_area = a, best = i;
    }
    return best;
}
static int nav_move(int from, float dx, float dy, uint64_t f) {  // the nearest live button in direction (dx, dy)
    float r[4];
    touch_rect(&g_buttons[from], r);
    float cx = r[0] + r[2] / 2, cy = r[1] + r[3] / 2, best_cost = 1e30f;
    int best = -1;
    bool in_popup = g_popup_born && g_buttons[from].born + 10 >= g_popup_born;
    // (2026-12-01, the phone menu) a target must lie past this one's edge that way (UP from the level slider's thumb took the
    // arrow beside it, 13 px higher); one whose span overlaps this one's across the move counts as straight that way (UP
    // from the slider's right arrow skipped DIFFICULTY, right above it, for DEEDS further up but centred); and the wide bars
    // along the bottom (the LVG level bar, a list's page dots) are no stops: A on the level bar tapped its middle and set
    // Neku's level, DOWN in the Pins grid went to the page dots. Nothing past the edge: the looser test as before.
    float half_along = (dx != 0 ? r[2] : r[3]) / 2;
    for (int pass = 0; pass < 2 && best < 0; pass++)
        for (int i = 0; i < g_nbuttons; i++) {
            if (i == from || !live(&g_buttons[i], f)) continue;
            if (g_carry == 2 && !carry_target(&g_buttons[i])) continue;  // (carrying: the slots, the list, the bin)
            if (in_popup && g_buttons[i].born + 10 < g_popup_born) continue;  // (what is under the popup)
            float q[4];
            touch_rect(&g_buttons[i], q);
            if (g_buttons[i].rect && q[2] > 400 && q[1] + q[3] / 2 > 600) continue;  // (a bottom bar)
            float vx = q[0] + q[2] / 2 - cx, vy = q[1] + q[3] / 2 - cy;
            float along = vx * dx + vy * dy, across = fabsf(vx * dy - vy * dx);
            if (along <= (pass == 0 ? half_along : 4)) continue;  // (not that way)
            bool overlap = dx != 0 ? (q[1] < r[1] + r[3] && r[1] < q[1] + q[3]) : (q[0] < r[0] + r[2] && r[0] < q[0] + q[2]);
            if (!overlap && across > along) continue;  // (more to the side than that way: not that way either)
            if (g_buttons[i].rect && g_buttons[i].name != g_bin_name) {  // (a touch rect over a button's own place - the top bar's,
                // drawn 30 px high: a double. Not the Pins bin target: it stands for the game's bin button under it)
                bool dup = false;
                for (int j = 0; j < g_nbuttons && !dup; j++) {
                    if (j == i || g_buttons[j].rect || !live(&g_buttons[j], f)) continue;
                    float w[4];
                    touch_rect(&g_buttons[j], w);
                    dup = fabsf(w[0] + w[2] / 2 - (q[0] + q[2] / 2)) < 40 && fabsf(w[1] + w[3] / 2 - (q[1] + q[3] / 2)) < 60;
                }
                if (dup) continue;
            }
            float cost = along + (overlap ? 0 : across * 2.5f);
            if (cost < best_cost) best_cost = cost, best = i;
        }
    return best < 0 ? from : best;
}
#define BIT(n) (1ull << (n))
// Walking the field (FieldManager.Seq_Fld_canMovePlayer: its state "Main", not leaving): the game's own controls have
// the pad - the stick walks Neku (FieldPlayerCol.State_Move), A is its "Fire1" - so the menu layer stands down; the
// field's HUD buttons would otherwise take A and the d-pad. Asked once a frame on the game's thread (twewy_input_context,
// from the controller read); the instance is FieldManager.mFieldManager (static: Il2CppClass +0xa0, via FieldManager_TypeInfo).
static bool g_field_free;
// The events' keyword (meme) menu (EventKeyWordMenu.isTouch, tools/patches.py replace_fn): its plates are taken by the
// game's Fire1 with the pointer on one (a touch on the player's pin: back, -2). Here: the d-pad picks the plate, A takes it
// (the first A shows the game's cursor on it, the second decides - as two touches did), B backs out. (Untested: no
// keyword menu reached yet in the test saves.)
static uint64_t g_kw_frame;
static int g_kw_cnt, g_kw_sel, g_kw_decide, g_kw_cancel, g_kw_preview, g_kw_auto;
static int g_kw_plates, g_kw_top, g_kw_x;
static uint64_t g_kw_decide_t;  // (the memes laid out, their top: the overlay's box on the d-pad's plate)
// (before the plates: the badge - EventDecide's pin - is touched, Fire1 with the pointer on it: S_BadgeTouchWait's
// IsBadgeTouch call, tools/patches.py patch - A, which passes as Fire1 then, answers yes)
static uint64_t g_kwb_frame, g_kwb_a;
// (a talk's end offering to imprint a meme - the pin's green tap prompt: EventManager.S_TalkEnd's IsBadgeTouch
// call, tools/patches.py patch - A goes on with the talk as before; X, the pin's button in the field, touches the pin)
static uint64_t g_tb_frame, g_tb_x, g_last_frame_x;
static bool g_hati_live;  // (Hachiko's polish up: EventHati)
static bool g_coin_live;  // (the Reaper coin board up: EventShinigami)
static float g_coin_x, g_coin_y;
static int g_coin_sel, g_coin_seal, g_coin_hold;
static uint64_t g_coin_frame_seen;
static uint64_t g_hati_frame_seen;
static float g_hati_x = 815, g_hati_y = 410;  // (the polish cursor: touch coordinates; starts on the statue)
static float g_neku_hx, g_neku_hy;  // (Neku's head: FieldPlayer.Seq_Fld_GetPlayerHeadScrPos, each free field frame)
static bool g_choice_live;
static int g_choice, g_choice_cnt, g_choice_set = -1, g_choice_decide;
static int g_choice_top;  // (EventChoice.mTopY @0x28: the first plate's centre, game pixels - the overlay's box)
// Scanning (FieldScan.get_instance -> Seq_Fld_IsWideState): reading minds is a touch on a person - in the game's TV mode
// the Joy-Con pointer's. Here the scan's cursor: either stick moves it (Neku stands still while scanning), A touches
// under it (the game's Fire1 at the pointer: AppInput.get_mousePosition, twewy_mouse_pos). Shown by the menu overlay's
// highlight (twewy_nav_highlight): the game's own pointer ring stays where the gyro would have put it.
static bool g_scan;
static bool g_scan_detail;  // (a person's thought open in the scan: FieldScanFukidasi state 2)
// The TIPS tutorial (TutorialManager: the new game's controls pages, the battles' TIPS): its next / OK and back icons
// (TutorialCommand: mScreenPosition @0x20, its sprite @0x10 hidden @0x198) are clicked with the mouse - nothing on a
// gamepad, and on a page with no button A did nothing at all. While one shows, A taps next / OK, B taps back.
// Their positions: UI units from the centre, y down, * 1.29 (measured: next at 347,240 = 1090,669).
static bool g_tut_live;
static float g_tut_next[2], g_tut_back[2];
static bool g_tut_has_next, g_tut_has_back;
// Its Joy-Con pointer page (the one asking to point it at the centre: page + mGraphicNumber @0x5c == 1) is passed with the
// pointer's mouse button, which never comes up here (Unity's Input.GetMouseButton stays down: isTouched @0x10c stays
// set and the page never takes a press). A there does what that page does when pressed: the next page (mCurrentIndex
// @0xc8 + 1) and its state (StateFuncs.SetState with the page's own state name, string literal slot 0x2954b68).
static bool g_tut_pointer_page;
static volatile int g_tut_advance;
// The mouse position (AppInput.get_mousePosition, twewy_mouse_pos) put on a tap for a few frames: the tutorial's
// pointer page asks GetMouseButton(0) at the mouse position - the hidden Joy-Con pointer's, mid-screen, not the touch's
static uint64_t g_mouse_until;
static float g_mouse_x, g_mouse_y;
static int g_scan_mode;  // (FieldScan.Seq_Fld_scanMode: 1 WIDE - people's thoughts up)
static int g_scan_tap;
static volatile int g_scan_dump;  // (debug: A in a scan - log the thoughts' table once)
// The thoughts that can be read (FieldScanFukidasi.fukidasi_tbl, the first cnt): where each is on screen (touch
// coordinates) this frame - they drift with the crowd. The scan's cursor locks onto the one it is near (g_scan_lock), and
// follows it while the stick rests; A then reads it (the game's hit test: field position within 90 x 30 of its mPos).
#define MAX_THOUGHTS 48  // (thoughts + Noise symbols on screen; the symbol table holds 128)
static float g_th_x[MAX_THOUGHTS], g_th_y[MAX_THOUGHTS];
static int g_th_i[MAX_THOUGHTS];
static int g_th_kind[MAX_THOUGHTS];  // (a Noise symbol's kind: FieldNSymbol.mKind @0x80 - for logs)  // (its index in the game's table)
static int g_th_n;           // (0: none / not in the reading part of the scan)
static int g_scan_lock = -1; // the thought the cursor is on (-1: free)
static int g_scan_cycle;     // L / R pressed: -1 / +1 (the previous / next thought, left to right)
static bool g_scan_encount;  // (FieldScan "Encount": a Noise tapped, the chain still open - only Noise are targets)
static bool g_enc_armed;     // (Encount: the player has moved the box since the tap - only then is a Noise picked; 2026-12-09)
static bool g_scan_seq;      // (R1, BUG-011: FieldScan in the battle sequence - Encount/UpDownEffect/ToBattle: the talk paths honour it; the scan-tap does NOT - BUG-004, Encount is the chain window)
static uint64_t g_tb_t0;     // (R3, BUG-011: frame ToBattle was entered - the ~10 s live-read window, 0 = re-armed)
static float g_scan_dx, g_scan_dy;  // the d-pad pressed in a scan (a direction to step)
// Screen (touch coordinates) -> the field's (FieldScanFukidasi.Update_Move's own: Camera.main.ScreenToWorldPoint of the
// mouse position, then FieldManager.WorldToFieldPos)
static bool screen_to_field(Cpu *c, float tx, float ty, float out[2]) {
    c->x[0] = 0, c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0xCECDB0);  // Camera.get_main
    uint64_t cam = c->x[0];
    if (cam < GUEST_LO || cam >= GUEST_HI) return false;
    float in[3] = {tx, 720 - ty, 0};
    for (int i = 0; i < 3; i++) { uint32_t u; memcpy(&u, &in[i], 4); c->v[i] = u; }
    c->x[0] = cam, c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0xCECA98);  // Camera.ScreenToWorldPoint (Vector3 in and out: s0-s2)
    c->x[0] = 0, c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0xDF0A44);  // FieldManager.WorldToFieldPos (Vector2 out: s0-s1)
    for (int i = 0; i < 2; i++) { uint32_t u = (uint32_t)c->v[i]; memcpy(&out[i], &u, 4); }
    return isfinite(out[0]) && isfinite(out[1]);
}  // (frames into a scan touch: 1-3 down, 4 up, 5-12 down, then done)
static float g_cur_x = 640, g_cur_y = 360;  // touch coordinates (1280x720, y down)
static int32_t g_stick_rx, g_stick_ry;
// In a battle (BattleManager.mBattleManager, static via BattleManager_TypeInfo; not IsSceneLoading @0x30, IsFinishScene
// @0x31, IsPause @0x32, IsStop @0x33): the battle's own controls have the pad - the menu layer stands down (it took the
// pause button); paused or stopped (the pause menu, a battle's TIPS) it is back.
static bool g_battle_live;
static bool g_battle_paused;  // (the battle's pause menu: BattleManager.IsPause)
static int32_t g_stick_lx, g_stick_ly;  // (the left stick, from the controller read: twewy_set_stick)

// The battle's gamepad layer. The battle is played by touch (handheld): Neku moves when dragged, pins fire on gestures -
// a tap, a slash, a drag... So the pad makes those gestures where they belong: the left stick holds a finger on the ground the way
// it points, a step ahead of him each frame (where he runs: he keeps running), and the face buttons make one gesture type each
// at the target - the game's lock-on target, else the nearest enemy: A a tap on it, X a slash through it, Y a drag
// through it (from beside it, on the ground), B a tap on Neku. A pin fires from the button of its gesture. Positions: BattleObject.ScreenPosition
// (@0xd4, battlefield units) less the camera's view rectangle (BattleCamera.CameraDrawRect @0x74, 960x540 of them),
// to touch coordinates (x 4/3: the touch screen is 1280x720).
typedef struct {
    bool have, target, ptarget, nbox, tbox, pbox, trig_player, alt;
    float nx, ny, tx, ty, px, py;
    float ax, ay, ab[4];        // (alt: the nearest foe a TAP can reach when the target is all inside Neku's box)
    float nb[4], tb[4], pb[4];  // (touch boxes x0,y0,x1,y1: Neku's and the target's - BattleTouch.GetIsTouchObject)
    int cmd;             // (BattleTouch.mTouchCommand now)
    uint64_t held_psych; // (BattlePlayer.mPsychics: the psych Neku is doing, 0 none)
    int hp, hpmax;       // (Neku's)
    int speed;           // (his walking speed, percent: BattlePlayer.ReviseMove)
    int nfb;             // (every foe's touch box on screen: a tap on open ground keeps off them)
    float fb[16][4];
    bool ctarget;        // (the nearest foe a catching pin can take - Freeze, RockBind: PsychicUtility.IsCatchObject, flag
    float cx, cy, cb[4]; // 0x200 and catch priority @0x54 <= 4 - its spot / box)
    bool rhyme;          // (Konishi's glowing spot, the Rhyme pin's round - her BOSS02_03 body's ground spot)
    float rx, ry;
    bool obs;            // (the obstacle nearest Neku on screen - a car, a sign: BattleManager.ObstacleList @0x138 - its spot / box)
    float ox, oy, obx[4];
} BattlePos;  // (p*: the partner's target)
static BattlePos g_bt;
// (2026-12-06, L2) the BattleManager and the camera view rect + touch scale of the frame battle_positions last ran:
// the foes@press snapshot (foes_at_press, at pin_gesture time) reads the enemy list with these - the enemy log's own
// numbers. Stale by at most a frame (battle_positions runs every live frame, like the enemy log).
static uint64_t g_view_bm;
static float g_view_rc[4], g_view_k[2] = {1280.0f / 960.0f, 720.0f / 540.0f};
// The target: the game's own lock-on when it has one; else the one already targeted while it is on screen (no flicking
// between two about as near), else the nearest. ZR: the next one (by distance from Neku, round).
static uint64_t g_target_obj;
static uint64_t g_target_manual_until;  // (a target picked with ZR: kept until this presented frame)
static volatile int g_target_next;
// The pin deck in battle: BattleManager.BadgeList (ArrayList @0x110: _items @0x10, _size @0x18 - or the other way
// round, as the values show) of BattleBadge: BadgeIndex @0x38, Slot @0x44 (Main / Sub / Always), Param @0x28
// (BadgeData: Name @0x10, PsychicsID @0x24, PsychicsTrigger @0x38), Status @0xC8 (INIT BOOT REBOOT EXEC LOST DISABLE),
// IsPartnerBadge @0x9D. Read once a frame (memory only).
#define MAX_DECK 8
typedef struct { uint64_t badge; int index, slot, psych, trigger, status; char name[32]; } DeckPin;
static DeckPin g_deck[MAX_DECK + 1];  // (+ the partner's pin at PARTNER_K)
#define PARTNER_K MAX_DECK
static bool g_partner_pin;
static int g_ndeck;
// (2026-12-06, L3) each deck pin's last-seen gauge / status: the "gauge moved with no press" log
// (deck_untracked_watch) compares against these. Reset when a battle ends, so the next battle's deck starts fresh.
static float g_pin_seen_use[MAX_DECK];
static int g_pin_seen_st[MAX_DECK];
static bool g_pin_seen[MAX_DECK];
static bool g_bt_main_set = true;  // BattleManager.IsBadgeMainSlot (@0x1B3): the Main set is live
static int g_slot_switch;          // (reads left with the game's "X" down)
// (2026-12-06, F2) the host bit the game reads as its set-switch "X" (BadgeSlotUI.IsPushSlotButton): pin_buttons()
// caches it at every mapping change - the X-labeled button's bit, by label or by binding, like the pin buttons - and
// the 2-frame injection ORs it in instead of a hardcoded BIT(2): after a face-button rebind the two differ.
static uint64_t g_pin_x_bit = BIT(2);
static int g_pin_pending = -1, g_pin_pending_t;  // (a pin's gesture waiting for the set switch)
static uint64_t g_pin_pending_bit;
static uint64_t g_pin_pending_badge;  // (BUG-083: the pin the pending was MADE for - the deck can reorder while it waits)
static uint64_t g_pin_pending_at;  // (the frame the pending was made: its 150-frame busy drop counts from here, 2026-12-06)
// Neku takes pins only in some states: BattleManager.CheckBootBadge (-> BattleBadge.IsBoot -> twewy_pin_gate) runs only
// from BattlePlayer.GetIsBootActoin, called by Func_Idle / PreIdle / Move / Damage - not while he swings a sword pin,
// flies, is knocked down... A press then was lost (and a held pin's repeat came mid-swing). g_boot_poll: the last frame
// the game asked the pins; a press while it doesn't waits for it to ask again - pins_accepting() (below): the game
// asked within the last 2 frames (2026-12-04; the "(up to 60 frames)" was the old fixed wait, gone 2026-12-06).
static uint64_t g_boot_poll;
// The presses waiting their turn, in the order made (2026-12-04: some pins weren't attacking when their button was
// pressed): one waiting press was all there was - a second press took its place, and a press made while another pin's
// gesture ran CANCELLED that gesture, so X then A quickly was A alone (385 of a player's ~1900 presses that evening came to
// nothing with the pin ready). Now each press waits in line - one per pin (keyed by the pin's badge, not its deck slot:
// the deck reorder-compacts), a press of a pin already waiting is that press - and is made once Neku can take a pin and
// the one before it has fired (or plainly didn't take): up to 3 s (180 frames), then dropped with a log.
#define PQ_MAX 8
static struct { int j; uint64_t badge, bit, at; } g_pq[PQ_MAX];
static int g_pq_n;
static int g_pin_wait = -1;  // (kept for the peek tools: the first press waiting, else -1)
static bool pins_accepting(void) { return renderer_present_count() - g_boot_poll <= 2; }
// The partner's pin is asked too (BattleManager.CheckBootPartnerBadge -> IsBoot): IsValidBadge says no while she is busy
// (mid-attack: ~4-5 s between her attacks). ZL then waits up to 150 frames for her instead of being lost (12-04).
static uint64_t g_partner_poll, g_partner_ok, g_partner_wait_until;
static bool partner_ready(void) { return renderer_present_count() - g_partner_poll > 2 || renderer_present_count() - g_partner_ok <= 2; }
static int g_pin_repeat = -1;          // (a quick-gesture pin whose button is held: done again after a short gap)
static uint64_t g_pin_repeat_bit;
static bool g_pin_repeat_held;
static int g_pin_repeat_gap;
// One pin per button (tools/patches.py after_call at BattleBadge.IsBoot): the game boots every pin whose gesture a touch
// made - two slash pins both fire on one slash. While the battle layer plays, only the pin whose button made the
// gesture may boot (g_gate_badge, until g_gate_until or while its gesture / hold lasts); the stick's move drag boots
// none. Pins the pad has no gesture for (G_NONE: the automatic ones) are never held back. TWEWY_PIN_GATE=0: off.
static volatile uint64_t g_gate_badge;
static volatile uint64_t g_gate_until;
static volatile bool g_gate_on;  // (the battle layer drives the finger: set each battle frame)
#define GATE_PARTNER 1ull        // (g_gate_badge: the partner's pin, whichever object it is)
static void gate_pin(uint64_t badge, int frames) {
    g_gate_badge = badge;
    g_gate_until = renderer_present_count() + (uint64_t)frames;
}

// The partner's pin (BattleManager.PartnerBadge @0x118, a BattleBadgePartner: its icon at BadgePosition @0x80) and the
// sync special (SpecialBadgeButton @0x120: SpecialBadgeUI, BasePosition @0x68) - both fired by a touch on them: ZL / R3.
static bool g_partner_have, g_special_have;
static int g_special_sync;  // (SpecialBadgeUI.BadgeSyncValue @0xAC: the special takes a touch from 1000)
static float g_partner_ui[2], g_special_ui[2];
static void deck_untracked_watch(int n);  // (L3, defined after pin_press_result: it reads g_pr, declared below battle_deck)
static void battle_deck(uint64_t bm) {
#define GP(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
    {
        uint64_t pb = *(uint64_t *)(uintptr_t)(bm + 0x118), sb = *(uint64_t *)(uintptr_t)(bm + 0x120);
        g_partner_have = GP(pb), g_special_have = GP(sb);
        if (g_partner_have) g_partner_ui[0] = *(float *)(uintptr_t)(pb + 0x80), g_partner_ui[1] = *(float *)(uintptr_t)(pb + 0x84);
        if (g_special_have) g_special_ui[0] = *(float *)(uintptr_t)(sb + 0x68), g_special_ui[1] = *(float *)(uintptr_t)(sb + 0x6c);
        static int lp = -1, ls = -1;
        if (g_partner_have != lp || g_special_have != ls)
            LOG("[twewy] battle: partner pin %s (UI %.1f,%.1f), special %s (UI %.1f,%.1f)\n", g_partner_have ? "up" : "none",
                g_partner_ui[0], g_partner_ui[1], g_special_have ? "up" : "none", g_special_ui[0], g_special_ui[1]);
        lp = g_partner_have, ls = g_special_have;
        if (g_special_have) {   // SpecialBadgeUI: BadgeState @0xA8, BadgeSyncValue @0xAC (to 3000) - when R3 can fire
            static int lst = -9, lsv = -9;
            int st = *(int32_t *)(uintptr_t)(sb + 0xA8), sv = *(int32_t *)(uintptr_t)(sb + 0xAC);
            g_special_sync = sv;
            if (st != lst || abs(sv - lsv) >= 300)
                LOG("[twewy] special: state %d sync %d (frame %llu)\n", st, sv, (unsigned long long)renderer_present_count());
            lst = st, lsv = sv;
        }
    }
    uint64_t al = *(uint64_t *)(uintptr_t)(bm + 0x110);
    int n = 0;
    bool partner = false;
    if (GP(al)) {
        uint64_t a = *(uint64_t *)(uintptr_t)(al + 0x10), b = *(uint64_t *)(uintptr_t)(al + 0x18);
        uint64_t items = GP(a) ? a : GP(b) ? b : 0;
        int64_t size = GP(a) ? (int32_t)b : (int32_t)a;
        if (items && size > 0 && size <= 64) {
            uint64_t cap = *(uint64_t *)(uintptr_t)(items + 0x18);
            for (int64_t i = 0; i < size && i < (int64_t)cap && n < MAX_DECK; i++) {
                uint64_t bd = *(uint64_t *)(uintptr_t)(items + 0x20 + i * 8);
                if (!GP(bd)) continue;
                DeckPin d = {bd, *(int32_t *)(uintptr_t)(bd + 0x38), *(int32_t *)(uintptr_t)(bd + 0x44), -1, -1,
                             *(int32_t *)(uintptr_t)(bd + 0xC8), ""};
                uint64_t pa = *(uint64_t *)(uintptr_t)(bd + 0x28);
                if (GP(pa)) {
                    d.psych = *(int32_t *)(uintptr_t)(pa + 0x24), d.trigger = *(int32_t *)(uintptr_t)(pa + 0x38);
                    uint64_t nm = *(uint64_t *)(uintptr_t)(pa + 0x10);
                    if (GP(nm)) {
                        int32_t len = *(int32_t *)(uintptr_t)(nm + 0x10);
                        const uint16_t *u = (const uint16_t *)(uintptr_t)(nm + 0x14);
                        for (int k = 0; k < len && k < 31; k++) d.name[k] = u[k] < 128 ? (char)u[k] : '?';
                    }
                }
                if (*(uint8_t *)(uintptr_t)(bd + 0x9D)) {  // IsPartnerBadge: the partner's pin - ZL, its own gesture
                    static uint64_t lpb;
                    static int lps = -9;
                    if (bd != lpb || d.status != lps)
                        LOG("[twewy] partner pin \"%s\" psych %d trigger %d status %d use %.0f/%.0f only %d\n", d.name, d.psych,
                            d.trigger, d.status, *(float *)(uintptr_t)(bd + 0xD4), *(float *)(uintptr_t)(bd + 0xD8),
                            *(uint8_t *)(uintptr_t)(bd + 0xD0));
                    lpb = bd, lps = d.status;
                    g_deck[PARTNER_K] = d, partner = true;
                    continue;
                }
                g_deck[n++] = d;
            }
        }
    }
    for (int i = 1; i < n; i++)  // (in deck order)
        for (int j = i; j > 0 && g_deck[j].index < g_deck[j - 1].index; j--) {
            DeckPin t = g_deck[j]; g_deck[j] = g_deck[j - 1]; g_deck[j - 1] = t;
        }
    static uint64_t sig;
    uint64_t sg = (uint64_t)n;
    for (int i = 0; i < n; i++) sg = sg * 1000003 ^ g_deck[i].badge ^ ((uint64_t)g_deck[i].psych << 20);
    if (sg != sig) {
        sig = sg;
        // (BUG-082, 2026-12-06: the deck reordered or changed - slot i's occupant is no longer last frame's, so the
        // slot-keyed seen-array is stale: re-baseline it instead of logging a false "gauge moved with no press".
        // deck_untracked_watch runs later in this same frame and re-sees the new arrangement.)
        for (int i = 0; i < MAX_DECK; i++) g_pin_seen[i] = false;
        for (int i = 0; i < n; i++)
            LOG("[twewy] deck %d: \"%s\" index %d slot %d psych %d trigger %d status %d icon %.1f,%.1f\n", i, g_deck[i].name,
                g_deck[i].index, g_deck[i].slot, g_deck[i].psych, g_deck[i].trigger, g_deck[i].status,
                *(float *)(uintptr_t)(g_deck[i].badge + 0x80), *(float *)(uintptr_t)(g_deck[i].badge + 0x84));
    }
    {   // each pin's state as it changes (a pin booting = it fired): BOOT 1 REBOOT 2 EXEC 3
        static float lastuse[MAX_DECK];  // (BattleBadge.UseNow @0xD4: the gauge a use spends - a pin used, it moves)
        for (int i = 0; i < n; i++) {
            float u = *(float *)(uintptr_t)(g_deck[i].badge + 0xD4);
            if (fabsf(u - lastuse[i]) >= 1.0f) {
                LOG("[twewy] pin %d use %.0f -> %.0f (frame %llu)\n", i, lastuse[i], u, (unsigned long long)renderer_present_count());
                lastuse[i] = u;
            }
        }
        static int last[MAX_DECK] = {-1, -1, -1, -1, -1, -1, -1, -1};
        for (int i = 0; i < n; i++)
            if (g_deck[i].status != last[i]) {
                LOG("[twewy] pin %d \"%s\" state %d -> %d (frame %llu)\n", i, g_deck[i].name, last[i], g_deck[i].status,
                    (unsigned long long)renderer_present_count());
                last[i] = g_deck[i].status;
            }
    }
    {   // not in the list: the partner's BattleBadge is BattleManager +0x118 itself (its BadgePosition is the icon's)
        uint64_t pb = *(uint64_t *)(uintptr_t)(bm + 0x118);
        if (!partner && GP(pb)) {
            DeckPin d = {pb, *(int32_t *)(uintptr_t)(pb + 0x38), *(int32_t *)(uintptr_t)(pb + 0x44), -1, -1,
                         *(int32_t *)(uintptr_t)(pb + 0xC8), ""};
            uint64_t pa = *(uint64_t *)(uintptr_t)(pb + 0x28);
            if (GP(pa)) {
                d.psych = *(int32_t *)(uintptr_t)(pa + 0x24), d.trigger = *(int32_t *)(uintptr_t)(pa + 0x38);
                uint64_t nm = *(uint64_t *)(uintptr_t)(pa + 0x10);
                if (GP(nm)) {
                    int32_t len = *(int32_t *)(uintptr_t)(nm + 0x10);
                    const uint16_t *u = (const uint16_t *)(uintptr_t)(nm + 0x14);
                    for (int k = 0; k < len && k < 31; k++) d.name[k] = u[k] < 128 ? (char)u[k] : '?';
                }
            }
            static uint64_t lpb;
            static int lps = -9;
            static float lu = -1;
            float use = *(float *)(uintptr_t)(pb + 0xD4);
            if (pb != lpb || d.status != lps || fabsf(use - lu) >= 1)
                LOG("[twewy] partner badge \"%s\" psych %d trigger %d status %d request %d use %.0f/%.0f partner %d only %d psychics %s\n",
                    d.name, d.psych, d.trigger, d.status, *(int32_t *)(uintptr_t)(pb + 0xCC), use,
                    *(float *)(uintptr_t)(pb + 0xD8), *(uint8_t *)(uintptr_t)(pb + 0x9D), *(uint8_t *)(uintptr_t)(pb + 0xD0),
                    GP(*(uint64_t *)(uintptr_t)(pb + 0x30)) ? "yes" : "none");
            lpb = pb, lps = d.status, lu = use;
            if (d.psych >= 0) g_deck[PARTNER_K] = d, partner = true;
        }
    }
    g_ndeck = n;
    g_partner_pin = partner;
    deck_untracked_watch(n);  // (L3, 2026-12-06: a gauge / state moving with no press - S1 / S9's isolation check)
#undef GP
}
// The battle UI's own space (the special's BasePosition, the partner pin's BadgePosition) is no UI world * 0.75: R3 tapped
// 1370,291 - off the screen - and the partner icon tap did nothing. UICamera.TouchToScreen (SpecialBadgeUI.UICameraObject
// @0x60) is the game's touch -> that space, linear: asked at two touch points here, inverted for our taps.
#ifndef GP
#define GP(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
#endif
static bool g_ui_map_ok;
static float g_ui_a[2], g_ui_d[2];  // (TouchToScreen(0,0), and its change for a 1280x720 step)
static void ui_map_update(Cpu *c, uint64_t bm) {
    uint64_t sb = *(uint64_t *)(uintptr_t)(bm + 0x120);
    uint64_t cam = GP(sb) ? *(uint64_t *)(uintptr_t)(sb + 0x60) : 0;
    if (!GP(cam)) return;
    float r[2][2];
    for (int k = 0; k < 2; k++) {
        Cpu sv = *c;
        float x = k ? 1280.0f : 0.0f, y = k ? 720.0f : 0.0f;
        uint32_t ux, uy;
        memcpy(&ux, &x, 4), memcpy(&uy, &y, 4);
        c->x[0] = cam, c->x[1] = 0;
        c->v[0] = ux, c->v[1] = uy;
        guest_call(c, MAIN_BASE + 0x22D24C);  // UICamera.TouchToScreen(Vector2)
        uint32_t a = (uint32_t)c->v[0], b = (uint32_t)c->v[1];
        memcpy(&r[k][0], &a, 4), memcpy(&r[k][1], &b, 4);
        *c = sv;
    }
    float dx = r[1][0] - r[0][0], dy = r[1][1] - r[0][1];
    if (fabsf(dx) < 1 || fabsf(dy) < 1) return;
    if (!g_ui_map_ok || fabsf(g_ui_a[0] - r[0][0]) > 0.5f || fabsf(g_ui_d[0] - dx) > 0.5f)
        LOG("[twewy] battle UI space: touch 0,0 -> %.1f,%.1f, 1280,720 -> %.1f,%.1f\n", r[0][0], r[0][1], r[1][0], r[1][1]);
    g_ui_a[0] = r[0][0], g_ui_a[1] = r[0][1], g_ui_d[0] = dx, g_ui_d[1] = dy;
    g_ui_map_ok = true;
}
// a point of that space -> our touch coordinates (y down); false without the map
static bool ui_to_touch(const float ui[2], float *tx, float *ty) {
    if (!g_ui_map_ok) return false;
    float ux = (ui[0] - g_ui_a[0]) / g_ui_d[0] * 1280.0f, uy = (ui[1] - g_ui_a[1]) / g_ui_d[1] * 720.0f;  // (Unity: y up)
    *tx = ux, *ty = 720.0f - uy;
    return true;
}
static int g_gest_n, g_hold;  // (defined below: a gesture / held press running - its target is kept until it ends)
// (2026-12-06) lead tuning hooks (T4b, DESIGN §3 Q5b): TWEWY_LEAD_FRAMES / TWEWY_LEAD_CLAMP /
// TWEWY_LEAD_SKIP - the lead's frames of enemy motion, its per-axis px clamp, and the speed at which
// the lead is skipped (a teleport / knock-back is no motion). Defaults 3/60/40 keep the pre-hook
// behaviour exactly; parsed once (the lead runs every battle frame), garbage, negative or absent falls
// back to the default with a loud warning - 0 is a valid value for FRAMES (no lead) and SKIP (never skip,
// BUG-084). The grid that bakes the winner in as default is a later task.
static int g_lead_frames = -1, g_lead_clamp = -1, g_lead_skip = -1;
static int lead_env(const char *name, int dflt, int allow_zero) {
    const char *s = getenv(name);
    if (!s || !*s) return dflt;
    char *end;
    long v = strtol(s, &end, 10);
    // (BUG-084, 2026-12-06: 0 is a valid tuning value, not garbage - FRAMES=0 means no lead at all,
    // SKIP=0 means never skip (fabsf(cvx) < 0 is never true) - so 0 is accepted where allow_zero.
    // Anything that does fall back (garbage, negative, overflow, or 0 where it is meaningless) is
    // warned loudly: a grid run must never silently measure the default instead of its own value.)
    if (*end || v < 0 || v > 2147483647L || (v == 0 && !allow_zero)) {
        LOG("[twewy] WARNING: %s=\"%s\" rejected - falling back to the default %d\n", name, s, dflt);
        return dflt;
    }
    return (int)v;
}
static void lead_params(void) {
    if (g_lead_frames < 0) {
        g_lead_frames = lead_env("TWEWY_LEAD_FRAMES", 3, 1), g_lead_clamp = lead_env("TWEWY_LEAD_CLAMP", 60, 0);
        g_lead_skip = lead_env("TWEWY_LEAD_SKIP", 40, 1);
        LOG("[twewy] lead hooks: frames=%d clamp=%d skip=%d\n", g_lead_frames, g_lead_clamp, g_lead_skip);
    }
}
static void battle_positions(Cpu *c, uint64_t bm) {
#define GP(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
    g_view_bm = bm;
    g_bt.have = g_bt.target = g_bt.ptarget = g_bt.ctarget = g_bt.rhyme = false;
    g_bt.nfb = 0;
    float cbest = 1e30f;
    {
        static uint64_t lastmap;
        uint64_t pf = renderer_present_count();
        if (!g_ui_map_ok || pf - lastmap > 60) lastmap = pf, ui_map_update(c, bm);
    }
    Cpu sv = *c;
    c->x[0] = 0;
    guest_call(c, MAIN_BASE + 0x23BE10);  // BattlePlayer.get_GetBattlePlayer
    uint64_t pl = c->x[0];
    *c = sv;
    if (!GP(pl)) return;
    uint64_t cam = *(uint64_t *)(uintptr_t)(pl + 0x128);  // BattlePlayer.BattleCameraObject
    if (!GP(cam)) return;
    const float *rc = (const float *)(uintptr_t)(cam + 0x74);
    if (rc[2] < 1 || rc[3] < 1) return;
    float kx = 1280.0f / rc[2], ky = 720.0f / rc[3];
    memcpy(g_view_rc, rc, sizeof g_view_rc), g_view_k[0] = kx, g_view_k[1] = ky;  // (L2: the foes@press snapshot's numbers)
    const float *sp = (const float *)(uintptr_t)(pl + 0xd4);
    g_bt.nx = (sp[0] - rc[0]) * kx, g_bt.ny = (sp[1] - rc[1]) * ky;
    g_bt.have = true;
    {   // Neku's touch box - BattleTouch.GetIsTouchObject for the PLAYER (type 1), tried BEFORE any foe by GetTouchObject:
        // |x - draw.x| < Thick + 72, draw.y - Height - 54 <= y <= draw.y + 90 (battlefield units; a foe's is only
        // draw.x +- Thick, draw.y - Height .. draw.y + 36). A touch that BEGINS in it is a touch on Neku
        // (BattleTouch.mTouchTriggerObject = the player): he is moved, the pin's gesture is none (Pyrokinesis refuses a
        // drag begun on him outright, GetIsBootPsychic). It is about 250 x 320 touch px: a foe near him had the pins'
        // gestures begin on him and nothing fired (2026-12-03: a pin charged and ready, and its button
        // press did nothing - 6 of 12 flame-pin presses in one session).
        const float *dp = (const float *)(uintptr_t)(pl + 0xec);
        float th = *(float *)(uintptr_t)(pl + 0x64), hh = *(float *)(uintptr_t)(pl + 0x60);
        g_bt.nbox = th >= 0 && th < 400 && hh >= 0 && hh < 800 && dp[1] > -2000 && dp[1] < 4000;
        if (g_bt.nbox) {
            g_bt.nb[0] = (dp[0] - th - 72 - rc[0]) * kx, g_bt.nb[2] = (dp[0] + th + 72 - rc[0]) * kx;
            g_bt.nb[1] = (dp[1] - hh - 54 - rc[1]) * ky, g_bt.nb[3] = (dp[1] + 90 - rc[1]) * ky;
        }
        uint64_t bt = *(uint64_t *)(uintptr_t)(pl + 0x180);  // BattlePlayer.mBattleTouch: what the game made of the touch
        g_bt.trig_player = GP(bt) && *(uint64_t *)(uintptr_t)(bt + 0xa8) == pl;  // (mTouchTriggerObject)
        {   // (test only) TWEWY_TEST_FULL_HP=1: Neku's HP kept full - the soaks' pad doesn't dodge, and a test that dies never
            // reaches the results it is there to clear
            static int fh = -1;
            if (fh < 0) fh = getenv("TWEWY_TEST_FULL_HP") != NULL;
            int32_t mx = *(int32_t *)(uintptr_t)(pl + 0x8c);
            if (fh && mx > 0 && mx < 100000) *(int32_t *)(uintptr_t)(pl + 0x88) = mx;
            static int lh = -1;  // (test only) TWEWY_TEST_LOW_HP=1: no more than 1 HP - the next hit is the GAME OVER (its menu's test)
            if (lh < 0) lh = getenv("TWEWY_TEST_LOW_HP") != NULL;
            if (lh && *(int32_t *)(uintptr_t)(pl + 0x88) > 1) *(int32_t *)(uintptr_t)(pl + 0x88) = 1;
        }
        g_bt.hp = *(int32_t *)(uintptr_t)(pl + 0x88), g_bt.hpmax = *(int32_t *)(uintptr_t)(pl + 0x8c);  // (BattleObject HP)
        g_bt.held_psych = *(uint64_t *)(uintptr_t)(pl + 0x188);  // (BattlePlayer.mPsychics: a psych Neku is doing now)
        if (!GP(g_bt.held_psych)) g_bt.held_psych = 0;
        g_bt.cmd = GP(bt) ? *(int32_t *)(uintptr_t)(bt + 0x4c) : 0;
        {   // Neku's walking speed (BattlePlayer.ReviseMove @0x1D4, percent): Noise that cling to him (mm.ENM000.S_SetKuttuku:
            // -10 each, up to 5) and the bosses' binds slow him - the game's own doing, logged as it changes (2026-12-04:
            // Neku's speed fell drastically in one battle). They let go when knocked away (DMG_BLOW) - the DS's
            // microphone way (BattleUtility.GetIsMicInput) is always no in Final Remix.
            static int lrm = -999;
            int rm = *(int32_t *)(uintptr_t)(pl + 0x1D4);
            g_bt.speed = rm;
            {   // (debug, TWEWY_LOG_FINGER) BattlePlayer @0x11C (the move mode GetIsBootMove reads under a controller style)
                // and @0x1D0 (mIsBootMoveBarrier) as they change - the barriers boot only while Neku is not set moving
                static int lf = -1, l11c = -9, l1d0 = -9;
                if (lf < 0) lf = getenv("TWEWY_LOG_FINGER") != NULL;
                int v11c = *(int32_t *)(uintptr_t)(pl + 0x11C), v1d0 = *(uint8_t *)(uintptr_t)(pl + 0x1D0);
                if (lf && (v11c != l11c || v1d0 != l1d0))
                    LOG("[twewy] neku move mode @0x11c %d, boot-move-barrier %d (frame %llu)\n", v11c, v1d0, (unsigned long long)renderer_present_count());
                l11c = v11c, l1d0 = v1d0;
            }
            if (rm != lrm) {
                if (lrm != -999 || rm != 100) LOG("[twewy] battle: Neku's speed %d%%%s\n", rm, rm < 100 ? " - slowed (Noise clinging to him, or a bind)" : "");
                lrm = rm;
            }
        }
        {   // (debug, TWEWY_LOG_BATTLE) Neku's state (BattlePlayer.Phase @0x148) as it changes: pins boot only from some
            static int lp = -1, lph = -99;
            if (lp < 0) lp = getenv("TWEWY_LOG_BATTLE") != NULL;
            int ph = *(int32_t *)(uintptr_t)(pl + 0x148);
            if (lp && ph != lph) LOG("[twewy] neku phase %d -> %d (frame %llu)\n", lph, ph, (unsigned long long)renderer_present_count());
            lph = ph;
        }
        static int lslash = -1, lastc;
        if (lslash < 0) lslash = getenv("TWEWY_LOG_SLASH") != NULL;
        if (lslash && g_bt.cmd == 4 && lastc != 4 && GP(bt)) {  // (debug: the slash the game took - BattleTouch @0x98 now /
            const float *sg = (const float *)(uintptr_t)(bt + 0x98);  // @0xA0 trigger, battlefield units - and each foe's
            LOG("[twewy] slash: %.1f,%.1f -> %.1f,%.1f (touch px %.0f,%.0f -> %.0f,%.0f) rect %.1f,%.1f\n", sg[2], sg[3], sg[0], sg[1],
                (sg[2] - rc[0]) * kx, (sg[3] - rc[1]) * ky, (sg[0] - rc[0]) * kx, (sg[1] - rc[1]) * ky, rc[0], rc[1]);
            uint64_t el2 = *(uint64_t *)(uintptr_t)(bm + 0x130);
            if (GP(el2)) {
                int32_t cnt = *(int32_t *)(uintptr_t)(el2 + 0x10);
                uint64_t items = *(uint64_t *)(uintptr_t)(el2 + 0x18);
                for (int k = 0; k < cnt && k < 16 && GP(items); k++) {
                    uint64_t e = *(uint64_t *)(uintptr_t)(items + 0x20 + 8 * k);
                    if (!GP(e)) continue;
                    const float *dp = (const float *)(uintptr_t)(e + 0xec);
                    LOG("[twewy] slash:   foe %d draw %.1f,%.1f thick %.1f height %.1f flag %#x box px %.0f..%.0f x %.0f..%.0f\n", k,
                        dp[0], dp[1], *(float *)(uintptr_t)(e + 0x64), *(float *)(uintptr_t)(e + 0x60), *(int32_t *)(uintptr_t)(e + 0x48),
                        (dp[0] - *(float *)(uintptr_t)(e + 0x64) - rc[0]) * kx, (dp[0] + *(float *)(uintptr_t)(e + 0x64) - rc[0]) * kx,
                        (dp[1] - *(float *)(uintptr_t)(e + 0x60) - rc[1]) * ky, (dp[1] - rc[1]) * ky);
                }
            }
        }
        lastc = g_bt.cmd;
    }
    {   // (debug) TWEWY_LOG_BATTLE: what the game makes of the touches - BattlePlayer.mBattleTouch (@0x180) .mTouchCommand
        // (@0x4c: 1 neutral, 2 click, 3 repeat, 4 slash, 5 push, 6 drag, 7 rub, 8 shake)
        static int log = -1, last = -1;
        if (log < 0) log = getenv("TWEWY_LOG_BATTLE") != NULL;
        uint64_t bt = *(uint64_t *)(uintptr_t)(pl + 0x180);
        if (log && GP(bt)) {
            int cmd = *(int32_t *)(uintptr_t)(bt + 0x4c);
            uint64_t trig = *(uint64_t *)(uintptr_t)(bt + 0xa8);  // (mTouchTriggerObject: the player, another, none)
            static uint64_t last_trig = 1;
            if (cmd != last || trig != last_trig)
                LOG("[twewy] battle touch command %d trigger %s (frame %llu)\n", cmd, !trig ? "none" : trig == pl ? "PLAYER" : "other",
                    (unsigned long long)renderer_present_count());
            last = cmd, last_trig = trig;
        }
    }
    {   // (test only) TWEWY_TEST_RUB=1: the battle's rub detector on without a rub pin (BattleTouch.EnableEtcCommand @0x30,
        // int[]: element 1 = RUB, bit 0 Main set / bit 1 Sub - GetIsRub runs only for an equipped rub pin's set)
        static int tr = -1;
        if (tr < 0) tr = getenv("TWEWY_TEST_RUB") != NULL;
        uint64_t bt = *(uint64_t *)(uintptr_t)(pl + 0x180), arr = GP(bt) ? *(uint64_t *)(uintptr_t)(bt + 0x30) : 0;
        if (tr && GP(arr) && *(uint32_t *)(uintptr_t)(arr + 0x18) > 1) *(int32_t *)(uintptr_t)(arr + 0x24) |= 3;
    }
    uint64_t lock = *(uint64_t *)(uintptr_t)(bm + 0x148);  // BattleManager.LockOnTargetObject (get_LockOnTargetObject)
    uint64_t best = 0;
    float bd = 1e30f;
    uint64_t cand[64];
    float cd[64], cx[64], cy[64], cb[64][4], cvx[64], cvy[64];
    // (each foe's motion, touch px a frame, from where it was last frame: the touch lands ~3 frames after these positions,
    // and a Noise darting about was not there any more - aimed where it will be; 2026-12-04: "they move around a lot")
    static struct { uint64_t e; float x, y; uint64_t f; } prevp[64];
    static int nprev;
    uint64_t pfnow = renderer_present_count();
    bool ccov[64];
    float pbest = 1e30f;
    int nc = 0;
    bool have_old = false;
    float off_d = 1e30f, off_x = 0, off_y = 0;  // (the nearest foe off screen: the fallback when none is on it)
    uint64_t off_e = 0;
    uint64_t el = *(uint64_t *)(uintptr_t)(bm + 0x130);  // EnemyList (ArrayList: _size @0x10, _items @0x18)
    if (GP(el)) {
        int32_t cnt = *(int32_t *)(uintptr_t)(el + 0x10);
        uint64_t items = *(uint64_t *)(uintptr_t)(el + 0x18);
        for (int k = 0; k < cnt && k < 64 && GP(items); k++) {
            uint64_t e = *(uint64_t *)(uintptr_t)(items + 0x20 + 8 * k);
            if (!GP(e)) continue;
            const float *ep = (const float *)(uintptr_t)(e + 0xd4);
            float ex = (ep[0] - rc[0]) * kx, ey = (ep[1] - rc[1]) * ky;
            {   // Konishi (Week 2 Day 7): her body in each round is an mm.BOSS02_0n (BattleMonster.mMonster @0x178). In the
                // fourth (BOSS02_03) she moves under the ground - PARTNERIGNORE, nothing to aim at - and a glowing spot
                // (mm.BOSS02.Badge in its light mode) follows her ScreenPosition, shown 3-4 s at a time: the Rhyme pin
                // (LimeSummoning: a tap, TouchCommand 2 - Rhyme lands where it was) is aimed there.
                uint64_t mo = *(uint64_t *)(uintptr_t)(e + 0x178);
                uint64_t mk = GP(mo) ? *(uint64_t *)(uintptr_t)mo : 0;
                uint64_t mn = GP(mk) ? *(uint64_t *)(uintptr_t)(mk + 0x10) : 0;
                const char *mname = mn >= GUEST_LO && mn < GUEST_HI ? (const char *)(uintptr_t)mn : "";
                if (!strncmp(mname, "BOSS02_0", 8) && mname[8] >= '0' && mname[8] <= '4' && !mname[9]) {
                    int32_t *hp = (int32_t *)(uintptr_t)(e + 0x88), mx = *(int32_t *)(uintptr_t)(e + 0x8c);
                    if (mname[8] == '3') g_bt.rhyme = true, g_bt.rx = ex, g_bt.ry = ey;
                    static char lastm;
                    if (lastm != mname[8]) {
                        lastm = mname[8];
                        LOG("[twewy] battle: Konishi's round %d (%s) - hp %d/%d, flag %#x, at %.0f,%.0f\n", mname[8] - '0' + 1, mname, *hp, mx,
                            *(int32_t *)(uintptr_t)(e + 0x48), ex, ey);
                    }
                    // (test only) TWEWY_TEST_BOSS_HP=1: her HP kept just over each round's end (0.8, 0.3, 0.1 of it -
                    // BOSS02_00..02_PHASE_END): the next hit ends the round; =2: just under it - the round's own
                    // S_FuncMain reads her HP each frame and moves on (the third round's end otherwise needs her shadow:
                    // she is PARTNERIGNORE there), so a test reaches the Rhyme pin's round in seconds
                    static int th = -1;
                    if (th < 0) th = getenv("TWEWY_TEST_BOSS_HP") ? atoi(getenv("TWEWY_TEST_BOSS_HP")) : 0;
                    float end = mname[8] == '0' ? 0.8f : mname[8] == '1' ? 0.3f : mname[8] == '2' ? 0.1f : -1;
                    float to = end + (th == 2 ? -0.01f : 0.01f);
                    if (th > 0 && end > 0 && mx > 0 && mx < 10000000 && *hp > (int32_t)(mx * to)) *hp = (int32_t)(mx * to);
                }
            }
            {   // (debug) TWEWY_LOG_ENEMIES: each enemy's screen position, its class, every 120 frames
                static int le = -1;
                if (le < 0) le = getenv("TWEWY_LOG_ENEMIES") != NULL;
                static uint64_t lf;
                uint64_t pf = renderer_present_count();
                if (le && (pf / 120 != lf || k > 0) && (k > 0 || pf / 120 != lf)) {
                    if (k == 0) lf = pf / 120;
                    if (pf / 120 == lf) {
                        uint64_t kl = *(uint64_t *)(uintptr_t)e;
                        uint64_t nm = GP(kl) ? *(uint64_t *)(uintptr_t)(kl + 0x10) : 0;
                        const float *dp = (const float *)(uintptr_t)(e + 0xec);
                        LOG("[twewy] enemy %d/%d %s screen %.0f,%.0f (raw %.1f,%.1f) draw %.1f,%.1f height %.1f hp %d/%d flag %#x req %d type %d lock %d\n",
                            k, cnt, nm >= GUEST_LO && nm < GUEST_HI ? (const char *)(uintptr_t)nm : "?", ex, ey, ep[0], ep[1], dp[0], dp[1],
                            *(float *)(uintptr_t)(e + 0x60), *(int32_t *)(uintptr_t)(e + 0x88), *(int32_t *)(uintptr_t)(e + 0x8c),
                            *(int32_t *)(uintptr_t)(e + 0x48), *(int32_t *)(uintptr_t)(e + 0x4c), *(int32_t *)(uintptr_t)(e + 0x58), e == lock);
                    }
                }
            }
            if (ex < -40 || ex > 1320 || ey < -40 || ey > 760) {  // (off screen: only the fallback, its spot clamped to the edge)
                int32_t f0 = *(int32_t *)(uintptr_t)(e + 0x48);
                float d0 = (ex - g_bt.nx) * (ex - g_bt.nx) + (ey - g_bt.ny) * (ey - g_bt.ny);
                if (!(f0 & (4 | 16 | 0x80000)) && d0 < off_d)
                    off_d = d0, off_e = e, off_x = fminf(fmaxf(ex, 40), 1240), off_y = fminf(fmaxf(ey, 60), 680);
                continue;
            }
            // (not one Neku can hit now: BattleObject.Flag @0x48 DEAD 4 / IGNORE 16 / NEKUIGNORE 0x80000 - the Day 3 boss's
            // parked bats (IGNORE) and the boss itself while it hides in the dark (NEKUIGNORE): the pins went at those)
            int32_t fl = *(int32_t *)(uintptr_t)(e + 0x48);
            {   // (a flying one - the boss - is drawn above its place on the ground: DrawPosition @0xEC; aimed at there)
                const float *dp = (const float *)(uintptr_t)(e + 0xec);
                if (fabsf(dp[1] - ep[1]) > 20 && dp[1] > -1000 && dp[1] < 2000) ex = (dp[0] - rc[0]) * kx, ey = (dp[1] - rc[1]) * ky;
            }
            float ebox[4];
            bool covered = false;  // (all of it inside Neku's touch box: a tap on it is a tap on him - small Noise at his feet)
            {   // (its box - BattleObject.IsSlashCheck's Rect(draw.x - Thick, draw.y - Height, 2 Thick, Height); a touch on
                // it, GetIsTouchObject, takes 36 more below: the slash box is in both. Drawn far from its ScreenPosition
                // when big - a Week 1 boss Noise's was 70 touch px off (Thick 84, Height 180) - so its middle is aimed
                // into this box)
                const float *dp = (const float *)(uintptr_t)(e + 0xec);
                float th = *(float *)(uintptr_t)(e + 0x64), hh = *(float *)(uintptr_t)(e + 0x60);
                if (!(th >= 0 && th < 400 && hh >= 0 && hh < 800)) th = 24, hh = 48;
                ebox[0] = (dp[0] - th - rc[0]) * kx, ebox[2] = (dp[0] + th - rc[0]) * kx;
                ebox[1] = (dp[1] - hh - rc[1]) * ky, ebox[3] = (dp[1] - rc[1]) * ky;
            }
            // (a strip of it at least 20 px wide outside his box + margin, or it counts as covered)
            covered = g_bt.nbox && ebox[0] > g_bt.nb[0] - 34 && ebox[2] < g_bt.nb[2] + 34 && ebox[1] > g_bt.nb[1] - 34 &&
                      ebox[3] < g_bt.nb[3] + 34;
            // (the partner's target: the nearest she can hit - PARTNERIGNORE 0x100000 - the boss Neku can't touch while dark;
            // one a tap can reach first - Shiki's pin wants the tap ON a foe (GetTouchObject), and a foe all inside Neku's
            // box can't be: 8 of 19 of her taps went to nothing, 12-04)
            if (!(fl & (4 | 16 | 0x100000))) {
                float pd = (ex - g_bt.nx) * (ex - g_bt.nx) + (ey - g_bt.ny) * (ey - g_bt.ny) + (covered ? 1e7f : 0);
                if (!g_bt.ptarget || pd < pbest) pbest = pd, g_bt.px = ex, g_bt.py = ey, g_bt.ptarget = true, memcpy(g_bt.pb, ebox, sizeof ebox), g_bt.pbox = true;
            }
            if (fl & (4 | 16 | 0x80000)) continue;
            float d = (ex - g_bt.nx) * (ex - g_bt.nx) + (ey - g_bt.ny) * (ey - g_bt.ny);
            if ((fl & 0x200) && !(fl & 0x16) && *(int32_t *)(uintptr_t)(e + 0x54) <= 4 && !covered && d < cbest)
                cbest = d, g_bt.ctarget = true, g_bt.cx = ex, g_bt.cy = ey, memcpy(g_bt.cb, ebox, sizeof ebox);
            memcpy(cb[nc], ebox, sizeof ebox);
            if (g_bt.nfb < 16) memcpy(g_bt.fb[g_bt.nfb++], ebox, sizeof ebox);
            ccov[nc] = covered;
            cvx[nc] = cvy[nc] = 0;
            for (int q = 0; q < nprev; q++)
                if (prevp[q].e == e) {
                    uint64_t df = pfnow - prevp[q].f;
                    if (df >= 1 && df <= 4) cvx[nc] = (ex - prevp[q].x) / df, cvy[nc] = (ey - prevp[q].y) / df;
                    break;
                }
            cand[nc] = e, cd[nc] = d, cx[nc] = ex, cy[nc] = ey, nc++;
            if (e == g_target_obj) have_old = true;
        }
    }
    {   // the obstacles (Psychokinesis T / S / D move them: their touch / slash / drag is ON one, not on a foe)
        g_bt.obs = false;
        float obd = 1e30f;
        uint64_t ol = *(uint64_t *)(uintptr_t)(bm + 0x138);
        if (GP(ol)) {
            int32_t cnt = *(int32_t *)(uintptr_t)(ol + 0x10);
            uint64_t items = *(uint64_t *)(uintptr_t)(ol + 0x18);
            for (int k = 0; k < cnt && k < 32 && GP(items); k++) {
                uint64_t o = *(uint64_t *)(uintptr_t)(items + 0x20 + 8 * k);
                if (!GP(o) || (*(int32_t *)(uintptr_t)(o + 0x48) & (4 | 16))) continue;
                const float *dp = (const float *)(uintptr_t)(o + 0xec);
                float th = *(float *)(uintptr_t)(o + 0x64), hh = *(float *)(uintptr_t)(o + 0x60);
                if (!(th >= 0 && th < 400 && hh >= 0 && hh < 800)) th = 24, hh = 48;
                float b[4] = {(dp[0] - th - rc[0]) * kx, (dp[1] - hh - rc[1]) * ky, (dp[0] + th - rc[0]) * kx, (dp[1] - rc[1]) * ky};
                float x = (b[0] + b[2]) / 2, y = (b[1] + b[3]) / 2;
                if (x < 20 || x > 1260 || y < 20 || y > 700) continue;
                float d = (x - g_bt.nx) * (x - g_bt.nx) + (y - g_bt.ny) * (y - g_bt.ny);
                if (d < obd) obd = d, g_bt.obs = true, g_bt.ox = x, g_bt.oy = y + 40, memcpy(g_bt.obx, b, sizeof b);
            }
        }
    }
    if (g_target_next && nc > 1) {  // (ZR: the next farther one, else the nearest)
        float cur = 1e30f;
        for (int i = 0; i < nc; i++) if (cand[i] == g_target_obj) cur = cd[i];
        int nx = -1;
        for (int i = 0; i < nc; i++)
            if (cand[i] != g_target_obj && cd[i] >= cur && (nx < 0 || cd[i] < cd[nx])) nx = i;
        if (nx < 0) for (int i = 0; i < nc; i++) if (cand[i] != g_target_obj && (nx < 0 || cd[i] < cd[nx])) nx = i;
        if (nx >= 0) g_target_obj = cand[nx], have_old = true, g_target_manual_until = renderer_present_count() + 300;
        LOG("[twewy] battle: ZR - next target (%d on screen)\n", nc);
    }
    g_target_next = 0;
    // The foe NEAREST NEKU, picked afresh at every press (2026-12-03: "all pins should target the nearest enemy";
    // before, the game's own lock-on came first - it can be a far one it last locked - and the old target stayed until
    // another was clearly nearer, so the flame pin went at foes across the screen). Kept only while a gesture or a held
    // press runs (it ends where it began: no jump mid-swipe) and for 5 s after ZR picked one. None on screen: the nearest
    // one off it, aimed at the screen's edge on its side (was 200 px beside Neku, nowhere near any foe).
    bool manual = renderer_present_count() < g_target_manual_until;
    bool busy = g_gest_n > 0 || g_hold != 0;
    (void)lock;
    for (int i = 0; i < nc; i++) {
        float d = cd[i];
        if (have_old && cand[i] == g_target_obj && (manual || busy)) d = -1;
        if (d < bd) bd = d, best = cand[i], g_bt.tx = cx[i], g_bt.ty = cy[i], memcpy(g_bt.tb, cb[i], sizeof g_bt.tb), g_bt.tbox = true;
    }
    {   // (the lead: 3 frames of its motion, at most 60 px - a teleport / knock-back is no motion;
        // the 3 / 60 / 40 are TWEWY_LEAD_FRAMES / TWEWY_LEAD_CLAMP / TWEWY_LEAD_SKIP, defaults = these)
        lead_params();
        int bi = -1;
        for (int i = 0; i < nc; i++) if (cand[i] == best) bi = i;
        if (bi >= 0 && fabsf(cvx[bi]) < g_lead_skip && fabsf(cvy[bi]) < g_lead_skip) {
            float lx = fminf(fmaxf(cvx[bi] * g_lead_frames, -g_lead_clamp), g_lead_clamp);
            float ly = fminf(fmaxf(cvy[bi] * g_lead_frames, -g_lead_clamp), g_lead_clamp);
            g_bt.tx += lx, g_bt.ty += ly, g_bt.tb[0] += lx, g_bt.tb[2] += lx, g_bt.tb[1] += ly, g_bt.tb[3] += ly;
        }
        nprev = 0;
        for (int i = 0; i < nc && nprev < 64; i++) prevp[nprev++] = (typeof(prevp[0])){cand[i], cx[i], cy[i], pfnow};
    }
    if (!best && off_e) best = off_e, g_bt.tx = off_x, g_bt.ty = off_y, g_bt.tbox = false;
    g_bt.alt = false;
    {   // (the target all inside Neku's box: the nearest one a tap can reach)
        int bi = -1, ai = -1;
        for (int i = 0; i < nc; i++) if (cand[i] == best) bi = i;
        if (bi >= 0 && ccov[bi])
            for (int i = 0; i < nc; i++) if (!ccov[i] && (ai < 0 || cd[i] < cd[ai])) ai = i;
        if (ai >= 0) g_bt.alt = true, g_bt.ax = cx[ai], g_bt.ay = cy[ai], memcpy(g_bt.ab, cb[ai], sizeof g_bt.ab);
    }
    g_target_obj = best;
    g_bt.target = best != 0;
#undef GP
}

// One finger for the battle: a gesture is a few points, the finger down on the first and moved through the rest
// (frames each, eased), then let go. The stick's drag shares it - a gesture goes first, the drag comes back after.
typedef struct { float x, y; int frames; } GPoint;
static GPoint g_gest[20];
static int g_gest_n, g_gest_i, g_gest_t;
static bool g_finger_down;
static int g_drag_rest;
static float g_move_lead = -1;  // (the move finger's distance ahead of Neku; -1: not down)
// Held gestures (the battle's PUSH and RUB): while the button stays down the finger stays on its spot - the target (A),
// Neku (B), following them as they move - or rubs back and forth across the target (R / ZR). A short press is a tap
// (CLICK), so mashing A is the game's REPEAT.
enum { HOLD_NONE, HOLD_TARGET, HOLD_NEKU, HOLD_RUB, HOLD_PUSH, HOLD_REPEAT, HOLD_SHAKE, HOLD_SWEEP, HOLD_DRAGON, HOLD_REPEAT_NEKU, HOLD_PK };
static int g_hold, g_hold_t;
static float g_hold_ux = 1, g_hold_uy, g_hold_k = 1;  // (a sweep's / shake's way across the foe, its length x: picked as it
                                                       // begins - off Neku)
static bool g_hold_btn;  // (its button still down: twewy_filter_buttons)
static uint64_t g_hold_bit;  // (the button it lasts while)
static float g_hold_x, g_hold_y;  // (a press stays where it began: the game's PUSH is within 24 px)
// Each pin's gesture, by its psych (BadgeParam.ePsychicsType - the names end in it: _S slash, _T tap, _D drag,
// _P press and hold, _R repeated taps, _K rub (kosuru), _Z a circle (the classes: VortexSaberCircle, ApportCircle..),
// _M shake (the DS's microphone pins), _BT a touch on the pin itself, _AT / AUTO by themselves).
// G_DASH: the dash pins (VelocityBase: VEROCITYATTACK_D, REBOUNDTACKLE_D, TELEPORTDASH_D) boot on PsychicUtility.IsBootSlide -
// a DRAG that began ON Neku (BattleTouch.GetIsTouchPlayer), not in Move mode, once the finger is 240 battlefield units
// from him (sqrMagnitude >= 57600 = 320 touch px): a fast drag from Neku toward the target, not the sweep beside it.
// G_SLASH_NEKU: REBOUNDTACKLE_S (VelocityClashS: BattleTouch.GetIsSlashObject(the player)) - a slash across Neku himself.
// Beat's partner pin (68) = G_PUSH: PsychicsBeat.GetIsBootPsychic wants a PUSH or DRAG command off Neku (taps never boot it).
// G_SLASH_DOWN: Joshua's partner pins (PsychicsJoshuaA/B.IsUnderSlash: SLASH, |vx| < |vy|, vy > 0) - a slash straight down.
// G_PK_THROW: the grab-and-throw pins (PsychokinesisD, the trigger 12-15 obstacle drags): a DRAG that began ON an obstacle -
// wiggle there (the game's Catch), drag to the foe (its Stay -> Move), then hold and charge the toss (Move: mThrowPower > 1
// -> DamagePhysics -> ThrowDamage). Freeze keeps G_DRAG_ON - it catches a foe in place, it does not throw (BUG-005).
// The DS microphone pins (_M: StreetLive, SonicBoom, VortexSaberMike, Twister) boot on RUB (command 7) in Final Remix.
enum { G_NONE, G_TAP, G_SLASH, G_DRAG, G_PUSH, G_REPEAT, G_RUB, G_CIRCLE, G_SHAKE, G_ICON, G_DASH, G_SLASH_NEKU, G_SLASH_DOWN, G_DRAG_ON, G_PUSH_NEKU, G_REPEAT_NEKU, G_TAP_GROUND, G_PK_THROW };
static const char *const g_gname[] = {"-", "tap", "slash", "drag", "press", "repeat", "rub", "circle", "shake", "pin touch", "dash",
                                      "slash across Neku", "slash down", "drag on the foe", "press on Neku",
                                      "taps on Neku", "tap on open ground", "pk grab-throw"};
static const uint8_t g_psych_gesture[80] = {
    G_CIRCLE, G_SLASH, G_TAP, G_SLASH, G_TAP, G_SLASH, G_TAP, G_PUSH, G_SLASH, G_REPEAT,      // 0-9
    G_SLASH, G_TAP, G_PUSH, G_TAP, G_REPEAT, G_RUB, G_PUSH, G_RUB, G_REPEAT, G_DRAG,           // 10-19
    G_PUSH, G_PUSH, G_CIRCLE, G_PUSH, G_PUSH, G_REPEAT, G_RUB, G_RUB, G_DASH, G_DASH,          // 20-29
    G_DASH, G_TAP, G_PUSH, G_PUSH, G_TAP, G_TAP, G_SLASH, G_DRAG, G_TAP, G_SLASH,              // 30-39
    G_REPEAT, G_RUB, G_CIRCLE, G_SLASH, G_SLASH, G_TAP, G_SLASH, G_DRAG, G_TAP, G_CIRCLE,      // 40-49
    G_TAP, G_DRAG, G_PUSH, G_SLASH, G_RUB, G_ICON, G_ICON, G_TAP, G_PUSH, G_PUSH,            // 50-59
    G_ICON, G_NONE, G_NONE, G_NONE, G_TAP, G_TAP, G_SLASH_DOWN, G_SLASH_DOWN, G_PUSH, G_DRAG,  // 60-69 (65 SHIKI, 66/67 JOSHUA_A/B,
                                                                                               // 68 BEAT: PsychicsBeat.GetIsBootPsychic
                                                                                               // 0x563b38 boots on TouchCommand 5/6
                                                                                               // (PUSH/DRAG) not begun on Neku, and keeps
                                                                                               // ClipPos as his target - a press held
                                                                                               // on the foe; a tap (1,2) never fires
                                                                                               // him: 2026-12-07, LT did nothing)
    G_RUB, G_SLASH, G_SLASH_NEKU, G_PUSH, G_SLASH, G_SLASH, G_SLASH, G_SLASH, G_TAP, G_TAP,       // 70-79
};
static float target_x(void), target_y(void);
static bool g_finger_for_beat;  // (set around Beat's own touches - beat_touch)
static bool g_touch_beat;       // (the touch down now, or the last one, was Beat's: twewy_beat_touch lets him follow it)
static bool g_press_partner;    // (the gesture running is the partner pin's - ZL's boot press, his too)
static void finger(bool down, float x, float y) {
    if (down && !g_finger_down) g_touch_beat = g_finger_for_beat || (g_press_partner && (g_gest_n || g_hold));
    {   // (debug) TWEWY_LOG_FINGER: the battle finger each frame it is set - down x,y / up, the held gesture and its frame
        static int lf = -1;
        if (lf < 0) lf = getenv("TWEWY_LOG_FINGER") != NULL;
        if (lf && (down || g_finger_down))
            LOG("[twewy] finger %s %.0f,%.0f hold %d t %d gest %d/%d btn %d (frame %llu)\n", down ? "down" : "up", x, y, g_hold, g_hold_t,
                g_gest_i, g_gest_n, (int)g_hold_btn, (unsigned long long)renderer_present_count());
    }
    if (down) {
        if (x < 1) x = 1;
        if (x > 1278) x = 1278;
        if (y < 1) y = 1;
        if (y > 718) y = 718;
        TouchPoint p = {(int)x, (int)y, 9};
        touch_set(1, &p);
    } else if (g_finger_down) touch_set(0, NULL);
    g_finger_down = down;
}
static float target_x(void) { return g_bt.target ? g_bt.tx : g_bt.nx + 200; }
static float target_y(void) { return g_bt.target ? g_bt.ty - 40 : g_bt.ny - 40; }
// ---- Keeping the pins' touches off Neku (2026-12-03). The game tries Neku's touch box first (see battle_positions): a
// gesture whose finger comes down in it is a touch on him, never a pin's. Every gesture that is the foe's is made to
// begin outside it (+ a margin that grows each time the game still says "on Neku": g_gest_retry), and taps / presses
// / rubs land on the part of the foe's own box that is outside his.
static int g_gest_retry;      // (retries of this press: the gesture began on Neku anyway)
static bool g_gest_avoid;     // (the running gesture is the foe's: it must not begin on Neku)
static int g_press_k = -1;    // (the pin whose gesture runs, its button)
static uint64_t g_press_bit;
// (each press, for its result line: pin_press_begin / pin_press_watch)
static struct { int k; uint64_t badge, bit; float use; int status; uint64_t at, done, first_at; unsigned cmds; int began, again_n; bool on; char busy[40]; } g_pr;
static bool g_auto_again;  // (pin_gesture called by pin_press_watch: the press didn't take - the same press, again)
static float neku_margin(void) { return 14 + 36 * g_gest_retry; }
static bool in_neku(float x, float y, float m) {
    return g_bt.nbox && x > g_bt.nb[0] - m && x < g_bt.nb[2] + m && y > g_bt.nb[1] - m && y < g_bt.nb[3] + m;
}
static bool on_screen(float x, float y) { return x >= 10 && x <= 1270 && y >= 10 && y <= 710; }
// The spot to touch the foe at: the usual one (its middle, 40 px over its feet), kept in its touch box, moved to the
// nearest spot of its box that is not in Neku's; a foe all inside his box: the nearest spot just outside his.
// clear: a tap's spot, which must be off Neku even if that is off the foe; else (a stroke's middle) a spot on the foe
// - off Neku if any of it is - the stroke itself begins off him (safe_stroke).
static void aim_from(float x, float y, const float *box, float *ax, float *ay, bool clear) {
    float m = neku_margin();
    if (box && box[2] - box[0] > 20 && box[3] - box[1] > 20)
        x = fminf(fmaxf(x, box[0] + 10), box[2] - 10), y = fminf(fmaxf(y, box[1] + 10), box[3] - 10);
    if (in_neku(x, y, m)) {
        float bx = x, by = y, bdist = 1e30f;
        if (box && box[2] - box[0] > 12 && box[3] - box[1] > 12)
            for (int i = 0; i <= 10; i++)
                for (int j = 0; j <= 10; j++) {
                    float px = box[0] + 6 + (box[2] - box[0] - 12) * i / 10, py = box[1] + 6 + (box[3] - box[1] - 12) * j / 10;
                    float d = (px - x) * (px - x) + (py - y) * (py - y);
                    if (!in_neku(px, py, m) && on_screen(px, py) && d < bdist) bdist = d, bx = px, by = py;
                }
        if (bdist > 1e29f && clear) {
            const float c[4][2] = {{g_bt.nb[0] - m - 4, y}, {g_bt.nb[2] + m + 4, y}, {x, g_bt.nb[1] - m - 4}, {x, g_bt.nb[3] + m + 4}};
            for (int i = 0; i < 4; i++) {
                float d = (c[i][0] - x) * (c[i][0] - x) + (c[i][1] - y) * (c[i][1] - y);
                if (on_screen(c[i][0], c[i][1]) && d < bdist) bdist = d, bx = c[i][0], by = c[i][1];
            }
        }
        x = bx, y = by;
    }
    *ax = x, *ay = y;
}
static bool g_aim_obs;  // (this press's gesture is on an obstacle: the Psychokinesis pins)
static bool g_aim_catch;  // (on a foe it can catch: Freeze, RockBind)
static void aim_point(float *ax, float *ay, bool clear) {
    if (g_aim_obs && g_bt.obs) { aim_from(g_bt.ox, g_bt.oy - 40, g_bt.obx, ax, ay, clear); return; }
    if (g_aim_catch && g_bt.ctarget) { aim_from(g_bt.cx, g_bt.cy - 40, g_bt.cb, ax, ay, true); return; }
    if (clear && g_bt.alt) { aim_from(g_bt.ax, g_bt.ay - 40, g_bt.ab, ax, ay, true); return; }  // (a tap: one it can reach)
    aim_from(target_x(), target_y(), g_bt.target && g_bt.tbox ? g_bt.tb : NULL, ax, ay, clear);
}
// A stroke through (ax,ay) along the unit (*vx,*vy): from a - v r0 to a + v r1. Turned 15 degrees at a time, either way, up
// to maxdeg, until it begins outside Neku's box, on screen - and clear of his box all the way if any turn is.
static float safe_stroke(float ax, float ay, float *vx, float *vy, float r0, float r1, float maxdeg) {
    float bx = *vx, by = *vy, m = neku_margin();
    static const float sc[3] = {1, 1.6f, 2.3f};  // (longer when the foe is by Neku: the stroke begins outside his box)
    for (int pass = 0; pass < 4; pass++)
        for (int st = 0; st * 15 <= maxdeg; st++)
            for (int sg = 1; sg >= -1; sg -= 2) {
                if (st == 0 && sg < 0) continue;
                float a = sg * st * 15 * 3.14159265f / 180, cs = cosf(a), sn = sinf(a);
                float ux = bx * cs - by * sn, uy = bx * sn + by * cs;
                float k = sc[pass < 1 ? 0 : pass - 1], sx = ax - ux * r0 * k, sy = ay - uy * r0 * k;
                if (in_neku(sx, sy, m) || !on_screen(sx, sy)) continue;
                bool clear = true;
                for (int i = 1; pass == 0 && i <= 12 && clear; i++) {
                    float t = -r0 + (r0 + r1) * i / 12;
                    clear = !in_neku(ax + ux * t, ay + uy * t, 4);
                }
                if (!clear) continue;
                *vx = ux, *vy = uy;
                return k;
            }
    return 1;
}
static void hold_start(int kind, const char *name) {
    g_gest_n = 0, g_hold = kind, g_hold_t = 0, g_hold_btn = true;
    g_move_lead = -1;
    LOG("[twewy] battle: %s\n", name);
}
static void gesture(const char *name, int n, const GPoint *pts) {
    g_hold = HOLD_NONE;
    g_move_lead = -1;
    memcpy(g_gest, pts, n * sizeof *pts);
    g_gest_n = n, g_gest_i = 0, g_gest_t = 0;
    LOG("[twewy] battle: %s (%.0f,%.0f -> %.0f,%.0f)\n", name, pts[0].x, pts[0].y, pts[n - 1].x, pts[n - 1].y);
}
// Once a game frame: the gesture's next finger position, else the stick's drag, else no finger.
// Beat's turn (2026-12-07: "I summon Beat ... I play as him, but he can't move from the right side of the screen";
// 2026-12-09, Konishi's fight: "when Beat is out I only seem to be controlling him while Neku stands still").
// Beat's partner pin (PsychicsBeat) is a turn of his own - FrameIn, then Move / Attack / Extension1 / Extension2 until
// his uses are spent (FrameOut) - and the game does not stop Neku during it: Neku walks and takes his pins as ever
// (BattlePlayer has no partner-wait state). In Move, Beat runs to wherever a PUSH / DRAG touch is (Func_Move:
// TouchCommand 5/6 -> MoveTargetPosition @0x1B8 = BattleTouch.ClipPos) and hits the foes he reaches (FindEnemy), a use
// each. Func_Move takes ANY push / drag - one begun on Neku too (no GetIsTouchPlayer test, unlike his boot) - so with one
// finger Neku's walk steered Beat as well, and the pad layer gave Beat the stick and every pin button for his whole turn:
// in Konishi's fourth round, where nothing of his lands, that turn never ended and Neku stood still to the game over.
// Now the two are split. tools/patches.py after_call in Func_Move (twewy_beat_touch) hides from Beat every touch the
// battle layer didn't make for him, and each has his own controls:
//   Neku - the left stick and the pin buttons, as in any battle;
//   Beat - ZL sends him at the foe he can hit (not a PARTNERIGNORE one), again every half second while held; the right
//          stick steers him (a finger led out from him).
// One finger at a time: Beat's touch is short (down by the foe, wiggled until his MoveTargetPosition moves - a few
// frames - then up) and Neku's walk resumes after it with a new touch on him. TWEWY_BEAT_TURN=0: no split (the game's own
// way: every push / drag is Beat's too, the stick walks Neku).
static const char *badge_class(uint64_t badge);
static int g_beat_turn;         // (0 no turn, 1 his turn but not in Move, 2 in Move - beat_turn_state)
static float g_beat_x, g_beat_y;  // (where he is, touch px)
static float g_beat_mt[2];        // (his MoveTargetPosition, touch px)
static bool g_beat_cmd_want, g_beat_cmd_held;  // (ZL: a command waiting for Move / a free finger; ZL held)
static uint64_t g_beat_cmd_at;    // (when ZL asked - dropped after 3 s with him not free)
static int g_beat_cmd_t, g_beat_cmd_gap;  // (the command touch's frame, 1..; frames to the next while ZL is held)
static float g_beat_cmd_x, g_beat_cmd_y, g_beat_cmd_mt0[2];
static bool g_beat_steer;         // (the right stick's finger is down)
static float g_beat_steer_lead;
static bool beat_split_off(void) {
    static int off = -1;
    if (off < 0) { const char *e = getenv("TWEWY_BEAT_TURN"); off = e && *e == '0'; }
    return off;
}
static int beat_turn_state(void) {
    static char last[24];
    char name[24] = "";
    int st = 0;
    if (!beat_split_off() && g_partner_pin && g_bt.have && !strcmp(badge_class(g_deck[PARTNER_K].badge), "PsychicsBeat")) {
        uint64_t ps = *(uint64_t *)(uintptr_t)(g_deck[PARTNER_K].badge + 0x30);
        uint64_t sf = ps >= GUEST_LO && ps < GUEST_HI ? *(uint64_t *)(uintptr_t)(ps + 0x28) : 0;
        uint64_t af = sf >= GUEST_LO && sf < GUEST_HI ? *(uint64_t *)(uintptr_t)(sf + 0x18) : 0;
        uint64_t nm = af >= GUEST_LO && af < GUEST_HI ? *(uint64_t *)(uintptr_t)(af + 0x20) : 0;
        if (nm >= GUEST_LO && nm < GUEST_HI) {
            int n = *(const int32_t *)(uintptr_t)(nm + 0x10);
            const uint16_t *u = (const uint16_t *)(uintptr_t)(nm + 0x14);
            for (int i = 0; i < n && i < (int)sizeof name - 1; i++) name[i] = u[i] < 128 ? (char)u[i] : '?', name[i + 1] = 0;
        }
        bool fin = ps >= GUEST_LO && ps < GUEST_HI && *(const uint8_t *)(uintptr_t)(ps + 0x20);  // (TaskBase.mIsFinish)
        if (!fin && !strcmp(name, "Move")) st = 2;
        else if (!fin && (!strcmp(name, "FrameIn") || !strcmp(name, "Attack") || !strncmp(name, "Extension", 9))) st = 1;
        if (st) {
            const float *sp = (const float *)(uintptr_t)(ps + 0x90);  // (PsychicsPartnerBase.ScreenPosition, battlefield units)
            const float *mt = (const float *)(uintptr_t)(ps + 0x1B8);
            g_beat_x = (sp[0] - g_view_rc[0]) * g_view_k[0], g_beat_y = (sp[1] - g_view_rc[1]) * g_view_k[1];
            g_beat_mt[0] = (mt[0] - g_view_rc[0]) * g_view_k[0], g_beat_mt[1] = (mt[1] - g_view_rc[1]) * g_view_k[1];
            static uint64_t lastlog;
            uint64_t f = renderer_present_count();
            if (st == 2 && f - lastlog >= 60) {
                lastlog = f;
                LOG("[twewy] beat: at %.0f,%.0f - heading for %.0f,%.0f, %s, uses %.0f; Neku at %.0f,%.0f\n", g_beat_x, g_beat_y,
                    g_beat_mt[0], g_beat_mt[1], g_beat_cmd_t ? "his command touch" : g_beat_steer ? "right stick" : g_finger_down ? "Neku's touch" : "no touch",
                    *(float *)(uintptr_t)(g_deck[PARTNER_K].badge + 0xD4), g_bt.nx, g_bt.ny);
            }
        }
    }
    if (strcmp(name, last)) {
        LOG("[twewy] beat: state %s -> %s%s\n", last[0] ? last : "-", name[0] ? name : "-",
            st == 2 ? " (his turn: ZL sends him at the foe, the right stick steers him; the left stick and the pins stay Neku's)" : "");
        memcpy(last, name, sizeof last);
    }
    if (!st) g_beat_cmd_want = false, g_beat_cmd_t = 0, g_beat_steer = false;
    return st;
}
static float beat_cx(float x) { return x < 16 ? 16 : x > 1264 ? 1264 : x; }
static float beat_cy(float y) { return y < 16 ? 16 : y > 704 ? 704 : y; }
static void beat_touch(bool down, float x, float y) { g_finger_for_beat = true; finger(down, x, y); g_finger_for_beat = false; }
static void aim_from(float x, float y, const float *box, float *ax, float *ay, bool clear);
static void aim_point(float *ax, float *ay, bool clear);
static bool in_neku(float x, float y, float m);
// Beat's touches, once a frame on his turn (battle_finger_frame, after Neku's pin gestures, which come first): true when
// the finger was his this frame (or lifted for him).
static bool beat_finger_frame(void) {
    uint64_t f = renderer_present_count();
    if (g_beat_cmd_gap > 0) g_beat_cmd_gap--;
    if (g_beat_cmd_held && !g_beat_cmd_want && !g_beat_cmd_t && !g_beat_cmd_gap) g_beat_cmd_want = true, g_beat_cmd_at = f;
    if (g_beat_cmd_want && f - g_beat_cmd_at > 180) {
        g_beat_cmd_want = false;
        LOG("[twewy] beat: ZL - he was not free to take it in 3 s, dropped\n");
    }
    if (g_beat_cmd_want && !g_beat_cmd_t && g_beat_turn == 2) {  // (a command: at the foe he can hit)
        float tx, ty;
        if (g_bt.ptarget) aim_from(g_bt.px, g_bt.py - 40, g_bt.pbox ? g_bt.pb : NULL, &tx, &ty, true);
        else if (g_bt.target) aim_point(&tx, &ty, true);
        else {
            g_beat_cmd_want = false, g_beat_cmd_gap = 30;
            LOG("[twewy] beat: ZL - no foe he can hit on screen\n");
            return false;
        }
        g_beat_cmd_want = false, g_beat_cmd_t = 1, g_beat_cmd_x = beat_cx(tx), g_beat_cmd_y = beat_cy(ty);
        memcpy(g_beat_cmd_mt0, g_beat_mt, sizeof g_beat_cmd_mt0);
        g_beat_steer = false;
        LOG("[twewy] beat: command - at the foe %.0f,%.0f (he is at %.0f,%.0f, Neku at %.0f,%.0f)\n", g_beat_cmd_x, g_beat_cmd_y,
            g_beat_x, g_beat_y, g_bt.nx, g_bt.ny);
    }
    if (g_beat_cmd_t > 0) {
        if (g_finger_down && !g_touch_beat) { finger(false, 0, 0); g_move_lead = -1; return true; }  // (Neku's touch: lift first)
        int t = g_beat_cmd_t++;
        bool took = t > 2 && (fabsf(g_beat_mt[0] - g_beat_cmd_mt0[0]) > 2 || fabsf(g_beat_mt[1] - g_beat_cmd_mt0[1]) > 2);
        if (took || t > 24 || g_beat_turn != 2) {
            if (!took) LOG("[twewy] beat: command touch not taken in %d frames%s\n", t, g_beat_turn != 2 ? " (he left Move)" : "");
            else LOG("[twewy] beat: command taken in %d frames - heading for %.0f,%.0f\n", t, g_beat_mt[0], g_beat_mt[1]);
            g_beat_cmd_t = 0, g_beat_cmd_gap = 30;
            beat_touch(false, 0, 0);
            g_drag_rest = 1, g_move_lead = -1;  // (a frame up, then Neku's walk again - a new touch on him)
            return true;
        }
        // (on the spot 2 frames, then back and forth 4 px a frame: a drag that never leaves it - HOLD_DRAGON's wiggle)
        int w = t - 2;
        float u = w <= 0 ? 0.5f : (w % 6) < 3 ? (w % 6) / 3.0f : (6 - w % 6) / 3.0f;
        beat_touch(true, g_beat_cmd_x - 6 + 12 * u, g_beat_cmd_y);
        return true;
    }
    float rx = g_stick_rx / 32767.0f, ry = -g_stick_ry / 32767.0f, m = sqrtf(rx * rx + ry * ry);
    if (m > 0.25f && g_beat_turn == 2) {  // (the right stick: down by Beat - off Neku - then drawn out ahead of him; he runs after it)
        if (g_finger_down && !g_touch_beat) { finger(false, 0, 0); g_move_lead = -1; return true; }
        if (m > 1) m = 1;
        float dx = rx / m, dy = ry / m, reach = 90 + 150 * m;
        if (!g_beat_steer) {
            float sx = g_beat_x, sy = g_beat_y;
            for (int i = 0; i < 8 && in_neku(sx, sy, 20); i++) sx += dx * 40, sy += dy * 40;  // (not on Neku: that would walk him)
            g_beat_steer = true, g_beat_steer_lead = 0;
            LOG("[twewy] beat: right stick - steering him (from %.0f,%.0f)\n", sx, sy);
            beat_touch(true, beat_cx(sx), beat_cy(sy));
            return true;
        }
        g_beat_steer_lead = g_beat_steer_lead + 10 < reach ? g_beat_steer_lead + 10 : reach;
        beat_touch(true, beat_cx(g_beat_x + dx * g_beat_steer_lead), beat_cy(g_beat_y + dy * g_beat_steer_lead));
        return true;
    }
    if (g_beat_steer) {  // (let go: up, then Neku's walk again)
        g_beat_steer = false;
        beat_touch(false, 0, 0);
        g_drag_rest = 1, g_move_lead = -1;
        return true;
    }
    return false;
}
// tools/patches.py after_call in PsychicsBeat.Func_Move, after its call of BattleTouch.get_TouchCommand (w0): Beat takes
// only the touches the battle layer made for him (beat_finger_frame, and ZL's boot press) - a push / drag that is Neku's
// walk or one of his pins' gestures reads as no command to him. Only while the battle layer drives the finger.
TWEWY_HOOK void twewy_beat_touch(Cpu *c) {
    uint32_t cmd = (uint32_t)c->x[0];
    if (beat_split_off() || !g_gate_on || g_touch_beat || (cmd != 5 && cmd != 6)) return;
    c->x[0] = 0;
    static uint64_t lastlog;
    uint64_t f = renderer_present_count();
    if (f - lastlog >= 120) lastlog = f, LOG("[twewy] beat: a %s that is Neku's - not his to follow\n", cmd == 5 ? "press" : "drag");
}
static void battle_finger_frame(int32_t lx, int32_t ly) {
    if (g_hold) {
        if (g_hold_t == 0 && g_finger_down) { finger(false, 0, 0); g_hold_t = -1; return; }  // (lift first: a new touch)
        if (g_hold_t < 0) g_hold_t = 0;
        g_hold_t++;
        float ax, ay;
        aim_point(&ax, &ay, !(g_hold == HOLD_SWEEP || g_hold == HOLD_SHAKE));
        if (g_hold_t == 1 && (g_hold == HOLD_SWEEP || g_hold == HOLD_SHAKE)) {
            // (a sweep starts on the foe's far side from Neku and comes back through it toward him - it began between them
            // before, often on him; a shake goes across. Turned until it begins off him; each retry a quarter turn more)
            float vx = ax - g_bt.nx, vy = ay - (g_bt.ny - 40), l = sqrtf(vx * vx + vy * vy);
            if (l < 1) vx = 1, vy = 0, l = 1;
            vx /= l, vy /= l;
            float ux = g_hold == HOLD_SWEEP ? -vx : -vy, uy = g_hold == HOLD_SWEEP ? -vy : vx;
            for (int r = 0; r < g_gest_retry; r++) { float t = ux; ux = -uy, uy = t; }
            if (g_hold == HOLD_SWEEP) g_hold_k = safe_stroke(ax, ay, &ux, &uy, 160, 128, 180);
            else g_hold_k = safe_stroke(ax, ay, &ux, &uy, 220, 220, 90);
            g_hold_ux = ux, g_hold_uy = uy;
        }
        if (g_hold_t == 4 && g_gest_avoid && g_bt.trig_player && g_gest_retry < 3 && g_hold != HOLD_NEKU) {
            g_gest_retry++;  // (began on Neku all the same: lift, then again - wider of him)
            LOG("[twewy] battle: the gesture began on Neku - again, %.0f px wider of him\n", neku_margin());
            g_hold_t = 0;
            finger(false, 0, 0);
            return;
        }
        int min_t = g_hold == HOLD_PUSH ? 40 : g_hold == HOLD_REPEAT ? 36 : g_hold == HOLD_RUB ? 45 : g_hold == HOLD_SHAKE ? 48 :
                    g_hold == HOLD_SWEEP ? 56 : g_hold == HOLD_DRAGON ? 50 : g_hold == HOLD_NEKU ? 40 :
                    g_hold == HOLD_REPEAT_NEKU ? 36 : g_hold == HOLD_PK ? 40 : 3;  // (a drag: still 8 frames, then through the foe and back twice - at 20
                    // a tap / a queued or retried press, its button up, lifted the finger 1 frame into the drag: SparkPoint
                    // 1 of 8, 2026-12-04)
        if (!g_hold_btn && g_hold_t > min_t) { g_hold = HOLD_NONE; g_drag_rest = 2; finger(false, 0, 0); return; }
        if (g_hold == HOLD_SWEEP) {  // (a drag: 8 frames beside the target, then through it and back, 12 frames a way)
            float sx = ax - g_hold_ux * 160 * g_hold_k, sy = ay - g_hold_uy * 160 * g_hold_k, ex = ax + g_hold_ux * 128,
                  ey = ay + g_hold_uy * 128;
            int t = g_hold_t - 8;
            float u = t <= 0 ? 0 : (t % 24) < 12 ? (t % 24) / 12.0f : (24 - t % 24) / 12.0f;
            finger(true, sx + (ex - sx) * u, sy + (ey - sy) * u);
        } else if (g_hold == HOLD_DRAGON) {  // (on the foe - a tap's spot - 6 frames, then back and forth across it 4 px a
            // frame, 18 px each way, following it: a drag (it moved) that never left the foe (no slash: slow))
            int t = g_hold_t - 6;
            float u = t <= 0 ? 0 : (t % 18) < 9 ? (t % 18) / 9.0f : (18 - t % 18) / 9.0f;
            finger(true, ax - 18 + 36 * u, ay);
        } else if (g_hold == HOLD_PK) {  // (grab-and-throw, BUG-005: 13 frames wiggling ON the obstacle - HOLD_DRAGON's own
            // wiggle, proven to hold the DRAG command through the game's Catch (its 10 frames) - then a drag to the foe at
            // <= 14 px a frame (at 20 the game reads a SLASH and drops the catch), which crosses the Stay -> Move drag
            // distance; then held there wiggling around the LIVE foe aim: the drag stays alive, mThrowPower climbs past 1
            // and the game throws the object (DamagePhysics -> ThrowDamage). No foe on screen: keep wiggling on the
            // obstacle - a grab-and-hold, the best the game allows with nothing to throw at.)
            float fx, fy;  // (the foe's aim, live: it moves as the foe does)
            bool foe = g_bt.target;
            if (foe) aim_from(target_x(), target_y(), g_bt.tbox ? g_bt.tb : NULL, &fx, &fy, true);
            else fx = ax, fy = ay;
            if (g_hold_t < 14) {
                int w = g_hold_t - 6;
                float u = w <= 0 ? 0 : (w % 18) < 9 ? (w % 18) / 9.0f : (18 - w % 18) / 9.0f;
                finger(true, ax - 18 + 36 * u, ay);
            } else {
                if (g_hold_t == 14) {  // (the drag's frame count, latched once: >= 16 frames so the way takes <= 14 px a frame)
                    float dx = fx - ax, dy = fy - ay, dl = sqrtf(dx * dx + dy * dy);
                    g_hold_k = foe ? fmaxf(16, ceilf(dl / 14)) : 0;
                }
                if (g_hold_t < 14 + (int)g_hold_k) {  // (the drag to the foe: Stay sees its distance from the touch's start
                    // point cross its threshold -> Move, the object follows the finger)
                    float u = (g_hold_t - 14) / g_hold_k;
                    finger(true, ax + (fx - ax) * u, ay + (fy - ay) * u);
                } else {  // (held: charge the toss - the same wiggle around the live foe aim, the DragVector keeping the
                    // game's Move alive while mThrowPower accumulates; released early it lifts at min_t (40 frames))
                    int w = g_hold_t - 6;
                    float u = w <= 0 ? 0 : (w % 18) < 9 ? (w % 18) / 9.0f : (18 - w % 18) / 9.0f;
                    finger(true, fx - 18 + 36 * u, fy);
                }
            }
        } else if (g_hold == HOLD_NEKU) finger(true, g_hold_x, g_hold_y);
        else if (g_hold == HOLD_REPEAT_NEKU) {  // (taps on Neku: 3 frames down, 3 up)
            if (g_hold_t % 6 < 3) finger(true, g_bt.nx, g_bt.ny - 60);
            else finger(false, 0, 0);
        }
        else if (g_hold == HOLD_TARGET) finger(true, ax, ay);
        else if (g_hold == HOLD_PUSH) finger(true, g_hold_x, g_hold_y);
        else if (g_hold == HOLD_REPEAT) {  // (taps: 3 frames down, 3 up, on the target)
            int ph = g_hold_t % 6;
            if (ph < 3) finger(true, ax, ay);
            else finger(false, 0, 0);
        } else if (g_hold == HOLD_SHAKE) {  // (shake: big strokes across the target, 6 frames each)
            int ph = g_hold_t % 12;
            float u = ph < 6 ? ph / 6.0f : (12 - ph) / 6.0f, w = ph < 6 ? -20 : 20;
            float r0 = 220 * g_hold_k;
            finger(true, ax + g_hold_ux * (-r0 + (r0 + 220) * u) - g_hold_uy * w, ay + g_hold_uy * (-r0 + (r0 + 220) * u) + g_hold_ux * w);
        } else {  // (rub - BattleTouch.GetIsRub: 5 turns of more than 170 degrees, each frame's move over 36 battlefield
                  // units (48 touch px), for 4 frames; checked after GetIsSlash, so first 15 frames still on the target -
                  // past the 0.2 s slash window - then 100 px strokes across it, turning every frame. The old 30 px
                  // rub moved 15 units a frame and never counted.)
            if (g_hold_t <= 15) finger(true, ax, ay);
            else finger(true, ax + ((g_hold_t & 1) ? 50 : -50), ay);
        }
        return;
    }
    if (g_gest_n) {
        if (g_gest_i == 0 && g_gest_t == 0 && g_finger_down) { finger(false, 0, 0); return; }  // (lift first: a new touch)
        if (g_gest_avoid && g_bt.trig_player && g_gest_retry < 3 && g_press_k >= 0 && g_gest_i == 0 && g_gest_t == 2 &&
            g_gest[0].frames >= 3) {
            g_gest_retry++;  // (the game took its first touch for one on Neku: lift, then again - wider of him)
            LOG("[twewy] battle: the gesture began on Neku - again, %.0f px wider of him\n", neku_margin());
            finger(false, 0, 0);
            extern void twewy_pin_gesture_again(void);
            twewy_pin_gesture_again();
            return;
        }
        const GPoint *a = &g_gest[g_gest_i], *b = &g_gest[g_gest_i + 1 < g_gest_n ? g_gest_i + 1 : g_gest_i];
        float u = a->frames > 0 ? (float)g_gest_t / a->frames : 1;
        finger(true, a->x + (b->x - a->x) * u, a->y + (b->y - a->y) * u);
        if (++g_gest_t >= a->frames) {
            g_gest_t = 0;
            if (++g_gest_i >= g_gest_n) { g_gest_n = 0; g_drag_rest = 2; }
        }
        return;
    }
    if (g_drag_rest > 0) { g_drag_rest--; g_move_lead = -1; finger(false, 0, 0); return; }  // (the gesture's finger lifted)
    if (g_beat_turn && beat_finger_frame()) return;  // (Beat's turn: his command touch / the right stick's)
    float m = sqrtf((float)lx * lx + (float)ly * ly) / 32767.0f;
    if (m > 0.25f && g_bt.have) {
        if (m > 1) m = 1;
        float dx = lx / 32767.0f / m, dy = -ly / 32767.0f / m;
        // The finger goes down ON Neku and is then drawn out ahead of him the way the stick points: a drag that begins
        // on the player is how the game moves him, never a pin's gesture. (It held a finger on the ground ahead of him
        // before: the game took that for a drag, and Pyrokinesis - a drag pin - went off while he ran; 2026-11-29.)
        // Drawn out at 10 px a frame up to the lead (further = the run), so the start is no slash.
        float reach = 90 + 150 * m;
        static float mdy = -1e9f;  // (TWEWY_MOVE_DY: where on Neku the finger goes down, px from his position; 0)
        if (mdy == -1e9f) mdy = getenv("TWEWY_MOVE_DY") ? (float)atof(getenv("TWEWY_MOVE_DY")) : 0;
        if (g_move_lead < 0) { g_move_lead = 0; finger(true, g_bt.nx, g_bt.ny + mdy); return; }
        g_move_lead = g_move_lead + 10 < reach ? g_move_lead + 10 : reach;
        finger(true, g_bt.nx + dx * g_move_lead, g_bt.ny + mdy + dy * g_move_lead);
    } else { g_move_lead = -1; finger(false, 0, 0); }
}
// The scan, once a frame. With thoughts up it is a menu of them: one is always highlighted (on entering, the one nearest
// the centre), a flick of either stick or the d-pad steps to the nearest one that way, L / R to the previous / next
// left to right, and the cursor sits on the highlighted one as it drifts with the crowd - A reads it. With none (or
// before they are up) the stick moves a free cursor (900 px/s at full tilt).
static void scan_cursor_frame_(void);
static int g_scan_lock_id = 0x7fffffff;  // (g_th_i of the one the cursor is on: its identity across list rebuilds)
static void scan_cursor_frame(void) {  // (+ a log line when the cursor goes onto another thought / Noise: scripted tests)
    int was = g_scan_lock;
    scan_cursor_frame_();
    g_scan_lock_id = g_scan_lock >= 0 && g_scan_lock < g_th_n ? g_th_i[g_scan_lock] : 0x7fffffff;
    if (g_scan_lock != was && g_scan_lock >= 0 && g_scan_lock < g_th_n)
        LOG("[twewy] scan: cursor on %s %d (kind %d, table %d) at %.0f,%.0f\n", g_th_i[g_scan_lock] < 0 ? "noise" : "thought", g_scan_lock,
            g_th_i[g_scan_lock] < 0 ? g_th_kind[g_scan_lock] : -1, g_th_i[g_scan_lock] < 0 ? -1 - g_th_i[g_scan_lock] : g_th_i[g_scan_lock],
            g_th_x[g_scan_lock], g_th_y[g_scan_lock]);
}
static void scan_cursor_frame_(void) {
    int32_t sx = abs(g_stick_lx) > abs(g_stick_rx) ? g_stick_lx : g_stick_rx;
    int32_t sy = abs(g_stick_ly) > abs(g_stick_ry) ? g_stick_ly : g_stick_ry;
    float x = sx / 32767.0f, y = -sy / 32767.0f;  // (y down, as the screen)
    float mag = sqrtf(x * x + y * y);
    static bool rest = true;
    float dx = g_scan_dx, dy = g_scan_dy;  // (the d-pad, from twewy_filter_buttons)
    g_scan_dx = g_scan_dy = 0;
    if (mag < 0.3f) rest = true;
    else if (rest && mag > 0.6f) rest = false, dx = x / mag, dy = y / mag;  // (a flick)
    // (the cursor stays on the same thought / symbol as the list is rebuilt - Noise symbols move and enter / leave the
    // screen, so a list index alone drifted onto another one: A tapped a different Noise than the one boxed)
    if (g_scan_lock >= 0 && g_scan_lock_id != 0x7fffffff && (g_scan_lock >= g_th_n || g_th_i[g_scan_lock] != g_scan_lock_id)) {
        int found = -1;
        for (int i = 0; i < g_th_n; i++) if (g_th_i[i] == g_scan_lock_id) found = i;
        g_scan_lock = found;
    }
    if (g_scan_lock >= g_th_n) g_scan_lock = -1;
    if (g_th_n == 0) {
        if (mag >= 0.15f) {
            g_cur_x += x * 15, g_cur_y += y * 15;
            if (g_cur_x < 10) g_cur_x = 10;
            if (g_cur_x > 1270) g_cur_x = 1270;
            if (g_cur_y < 10) g_cur_y = 10;
            if (g_cur_y > 710) g_cur_y = 710;
        }
        g_scan_cycle = 0;
        return;
    }
    if (g_scan_encount && g_scan_lock >= 0 && g_th_i[g_scan_lock] >= 0) g_scan_lock = -1;  // (Encount: Noise only)
    // (2026-12-09, a mission to erase only certain Noise, where one press chained in other Noise: the tapped
    // Noise leaves the list once it is in the chain, and the box used to jump straight to the nearest other one - so any
    // second A in the ~1.5 s chain window (a double press, a press to hurry the transition) chained a Noise he never
    // chose. Now the box stays on the tapped spot with nothing picked until he moves it - d-pad, a stick flick, L / R -
    // and that move picks the nearest Noise that way from the box. A with nothing picked does nothing (filter).)
    if (g_scan_encount && !g_enc_armed) {
        if (!g_scan_cycle && dx == 0 && dy == 0) { g_scan_lock = -1; return; }
        g_enc_armed = true;
        int best = -1;
        float bc = 1e30f;
        for (int i = 0; i < g_th_n; i++) {
            if (g_th_i[i] >= 0) continue;
            float vx = g_th_x[i] - g_cur_x, vy = g_th_y[i] - g_cur_y, cost;
            if (g_scan_cycle) {  // (L / R: the nearest to the left / right)
                if (vx * g_scan_cycle <= 0) continue;
                cost = fabsf(vx);
            } else {
                float along = vx * dx + vy * dy, across = fabsf(vx * dy - vy * dx);
                if (along <= 4) continue;
                cost = along + across * 2.0f;
            }
            if (cost < bc) bc = cost, best = i;
        }
        if (best < 0) {  // (none that way: the nearest)
            bc = 1e30f;
            for (int i = 0; i < g_th_n; i++) {
                if (g_th_i[i] >= 0) continue;
                float vx = g_th_x[i] - g_cur_x, vy = g_th_y[i] - g_cur_y, d = vx * vx + vy * vy;
                if (d < bc) bc = d, best = i;
            }
        }
        g_scan_cycle = 0;
        g_scan_lock = best;
        if (best < 0) return;
        g_cur_x = g_th_x[best], g_cur_y = g_th_y[best];
        return;
    }
    if (g_scan_lock < 0) {  // (the one nearest the cursor - the centre on entering)
        float bd = 1e30f;
        for (int i = 0; i < g_th_n; i++) {
            if (g_scan_encount && g_th_i[i] >= 0) continue;
            float ex = g_th_x[i] - g_cur_x, ey = g_th_y[i] - g_cur_y, d = ex * ex + ey * ey;
            if (d < bd) bd = d, g_scan_lock = i;
        }
    }
    if (g_scan_lock < 0) { g_scan_cycle = 0; return; }  // (Encount with no Noise left on screen: nothing to box)
    if (g_scan_cycle) {  // L / R: the neighbour by x (wrapping)
        float from = g_th_x[g_scan_lock];
        int best = -1;
        for (int i = 0; i < g_th_n; i++) {
            if (i == g_scan_lock || (g_th_x[i] - from) * g_scan_cycle <= 0 || (g_scan_encount && g_th_i[i] >= 0)) continue;
            if (best < 0 || (g_th_x[i] - g_th_x[best]) * g_scan_cycle < 0) best = i;
        }
        if (best < 0)
            for (int i = 0; i < g_th_n; i++)
                if (i != g_scan_lock && !(g_scan_encount && g_th_i[i] >= 0) &&
                    (best < 0 || (g_th_x[i] - g_th_x[best]) * g_scan_cycle < 0)) best = i;
        if (best >= 0) g_scan_lock = best;
    } else if (dx != 0 || dy != 0) {  // a direction: the nearest that way (as the menus' d-pad)
        float cx = g_th_x[g_scan_lock], cy = g_th_y[g_scan_lock], bc = 1e30f;
        int best = -1;
        for (int i = 0; i < g_th_n; i++) {
            if (i == g_scan_lock || (g_scan_encount && g_th_i[i] >= 0)) continue;
            float vx = g_th_x[i] - cx, vy = g_th_y[i] - cy;
            float along = vx * dx + vy * dy, across = fabsf(vx * dy - vy * dx);
            if (along <= 4) continue;
            float cost = along + across * 2.0f;
            if (cost < bc) bc = cost, best = i;
        }
        if (best >= 0) g_scan_lock = best;
    }
    g_scan_cycle = 0;
    if (g_scan_lock < 0) return;
    g_cur_x = g_th_x[g_scan_lock], g_cur_y = g_th_y[g_scan_lock];
}
TWEWY_HOOK void twewy_input_context(Cpu *c) {
    static uint64_t last;
    uint64_t f = renderer_present_count();
    if (f == last) return;
    last = f;
    bool free_ = false;
    // (until IL2CPP initialises it, the TypeInfo slot holds an encoded metadata token, not the class: guest pointers only)
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
    uint64_t klass = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29b0288);
    uint64_t statics = GPTR(klass) ? *(uint64_t *)(uintptr_t)(klass + 0xa0) : 0;  // (Il2CppClass.static_fields: +0xa0 here)
    uint64_t fm = GPTR(statics) ? *(uint64_t *)(uintptr_t)statics : 0;
    if (!GPTR(fm)) fm = 0;
#undef GPTR
    if (fm) {
        Cpu saved = *c;
        c->x[0] = fm, c->x[1] = 0;
        guest_call(c, MAIN_BASE + 0xE2221C);  // FieldManager.Seq_Fld_canMovePlayer
        free_ = (c->x[0] & 1) != 0;
        *c = saved;
    }
    {   // (test only) TWEWY_TEST_DECK=<psych>,<psych>,...: once the field is free, the equipped pins (PlayerParam.SetBadge -
        // SetBadgeArray of SetBadgeInfo: ID @0x10 = BadgeData.NameID, Slot @0x24) become the first pin of each of those
        // psychics (BadgeParam.GetBadgeData(i): NameID @0x18, PsychicsID @0x24) - every gesture type tried in real battles
        // without menus (2026-12-04, every pin checked). TWEWY_LOG_BADGES=1: the table, once.
        static int td = -1;
        static bool done;
        if (td < 0) td = getenv("TWEWY_TEST_DECK") || getenv("TWEWY_LOG_BADGES");
        if (td && free_ && !done) {
            done = true;
            Cpu sv = *c;
            c->x[0] = 0;
            guest_call(c, MAIN_BASE + 0x7C681C);  // BadgeParam.get_BadgeDataMax
            int nb = (int)(uint32_t)c->x[0];
            static int ids[1000], psy[1000], trig[1000];
            int n = 0;
            for (int i = 0; i < nb && i < 1000; i++) {
                c->x[0] = 0, c->x[1] = (uint64_t)i, c->x[2] = 0;  // (static: the index comes in w1)
                guest_call(c, MAIN_BASE + 0x7C68F8);  // BadgeParam.GetBadgeData(i)
                uint64_t bd = c->x[0];
                if (bd < GUEST_LO || bd >= GUEST_HI) continue;
                ids[n] = *(int32_t *)(uintptr_t)(bd + 0x18), psy[n] = *(int32_t *)(uintptr_t)(bd + 0x24), trig[n] = *(int32_t *)(uintptr_t)(bd + 0x38);
                if (getenv("TWEWY_LOG_BADGES")) LOG("[twewy] badge table %d: id %d psych %d trigger %d\n", i, ids[n], psy[n], trig[n]);
                n++;
            }
            c->x[0] = 0, c->x[1] = 0;
            guest_call(c, MAIN_BASE + 0x79BD90);  // PlayerParam.get_GetPlayerParam
            uint64_t pp = c->x[0];
            *c = sv;
            const char *e = getenv("TWEWY_TEST_DECK");
            uint64_t sb = pp >= GUEST_LO && pp < GUEST_HI ? *(uint64_t *)(uintptr_t)(pp + 0x20) : 0;
            uint64_t arr = sb >= GUEST_LO && sb < GUEST_HI ? *(uint64_t *)(uintptr_t)(sb + 0x10) : 0;
            if (e && arr >= GUEST_LO && arr < GUEST_HI) {
                uint32_t len = *(uint32_t *)(uintptr_t)(arr + 0x18);
                int k = 0;
                for (const char *q = e; q && *q && k < (int)len; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL, k++) {
                    int want = atoi(q), id = -1;
                    for (int i = 0; i < n; i++) if (psy[i] == want) { id = ids[i]; break; }
                    uint64_t sbi = *(uint64_t *)(uintptr_t)(arr + 0x20 + 8 * k);
                    if (id < 0 || sbi < GUEST_LO || sbi >= GUEST_HI) { LOG("[twewy] test deck: slot %d - no pin of psych %d\n", k, want); continue; }
                    *(uint16_t *)(uintptr_t)(sbi + 0x10) = (uint16_t)id;
                    *(int32_t *)(uintptr_t)(sbi + 0x24) = 0;  // (Main)
                    LOG("[twewy] test deck: slot %d = pin id %d (psych %d)\n", k, id, want);
                }
            } else if (e) LOG("[twewy] test deck: no SetBadge array (player %#llx)\n", (unsigned long long)pp);
        }
    }
    {   // Player 1 has a controller: AppInputBehaviour.mControllType[0] (@0x48, an int[]) = 1, as ControllerChangeEvent
        // sets it when a controller joins in handheld operation - ours joins before the game listens. With it,
        // UpdateControllDevice picks the Button style (the sticks, the game's button prompts) and Touch only while a
        // finger is down; without it the game stays on Touch and ignores the sticks (Neku didn't walk).
        Cpu sv = *c;
        c->x[0] = 0;
        guest_call(c, MAIN_BASE + 0x7B8164);  // AppInput.get_Behaviour
        uint64_t beh = c->x[0];
        *c = sv;
        if (beh >= GUEST_LO && beh < GUEST_HI) {
            uint64_t arr = *(uint64_t *)(uintptr_t)(beh + 0x48);
            if (arr >= GUEST_LO && arr < GUEST_HI && *(uint64_t *)(uintptr_t)(arr + 0x18) >= 1) {
                int32_t *t0 = (int32_t *)(uintptr_t)(arr + 0x20);
                static int nlog;
                if (*t0 != 1) {
                    if (nlog++ < 3) LOG("[twewy] player 1 control type %d -> 1 (controller)\n", *t0);
                    *t0 = 1;
                }
            }
            // The TV mode's Joy-Con pointer ring (AimingPointer, AppInputBehaviour.GetAimingPointer) stood in the middle
            // of the screen, aimed by nothing: hidden (AimingPointer.set_PointerActive(false) - its GameObjects only).
            // TWEWY_KEEP_POINTER=1 keeps it.
            static int keep = -1;
            if (keep < 0) keep = getenv("TWEWY_KEEP_POINTER") && *getenv("TWEWY_KEEP_POINTER") == '1';
            if (!keep) {
                c->x[0] = beh, c->x[1] = 0, c->x[2] = 0;
                guest_call(c, MAIN_BASE + 0x7BA748);  // AppInputBehaviour.GetAimingPointer(0)
                uint64_t ap = c->x[0];
                if (ap >= GUEST_LO && ap < GUEST_HI && !(ap & 7)) {
                    c->x[0] = ap, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x7B54FC);  // AimingPointer.get_PointerActive
                    if (c->x[0] & 1) {
                        c->x[0] = ap, c->x[1] = 0, c->x[2] = 0;
                        guest_call(c, MAIN_BASE + 0x7B549C);  // AimingPointer.set_PointerActive(false)
                        static int plog;
                        if (plog++ < 3) LOG("[twewy] Joy-Con pointer ring hidden\n");
                    }
                    uint64_t sp = *(uint64_t *)(uintptr_t)(ap + 0x18);  // its SwitchPointer (mDefaultPointer): the ring
                    if (sp >= GUEST_LO && sp < GUEST_HI && !(sp & 7) && !*(uint8_t *)(uintptr_t)(sp + 0x1a0)) {
                        c->x[0] = sp, c->x[1] = 1;
                        guest_call(c, MAIN_BASE + 0x5F1FEC);  // SwitchPointer.set_HideFlg(true) (mHideFlg @0x1a0)
                        static int hlog;
                        if (hlog++ < 3) LOG("[twewy] Joy-Con pointer drawing hidden\n");
                    }
                }
                *c = sv;
            }
        }
    }
    {
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
        uint64_t bk = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29af8d8);
        uint64_t bs = GPTR(bk) ? *(uint64_t *)(uintptr_t)(bk + 0xa0) : 0;
        uint64_t bm = GPTR(bs) ? *(uint64_t *)(uintptr_t)bs : 0;
        bool live = false, paused = false;
        if (GPTR(bm)) {
            const uint8_t *fl = (const uint8_t *)(uintptr_t)(bm + 0x30);
            live = !fl[0] && !fl[1] && !fl[2] && !fl[3];
            paused = !fl[0] && !fl[1] && fl[2];
        }
        // (not the GAME OVER: the battle stops the same way when Neku falls - his HP 0 - and its menu is up. Taken for the
        // pause, A there also tapped the escape choice's spot, centre screen: on the game over menu that is a row, and an
        // A meant for change pins and retry became the retry at Easy - 2026-12-04)
        if (paused && (g_bt.hp <= 0 || renderer_present_count() - g_go_frame <= 60)) paused = false;
        g_battle_paused = paused;
#undef GPTR
        if (live != g_battle_live) LOG("[twewy] battle: %s\n", live ? "live (battle controls)" : "not live (menu layer)");
        // (2026-12-01) a battle that ends with the finger down (a held pin - Y's sweep, a push - or the stick's walk) left the
        // touch screen pressed for good: the battle frame lifts it and stops running here. The results' OK then took no tap and
        // A did nothing - the game stuck on RESULTS. Everything the battle layer holds is let go when it stops being live.
        if (!live && g_battle_live) {
            g_hold = HOLD_NONE, g_gest_n = 0, g_pin_repeat = -1, g_pin_pending = -1, g_pin_wait = -1, g_pq_n = 0, g_partner_wait_until = 0;
            for (int i = 0; i < MAX_DECK; i++) g_pin_seen[i] = false;  // (L3: the next battle's deck starts fresh)
            finger(false, 0, 0);
        }
        if (live) battle_positions(c, bm), battle_deck(bm), g_bt_main_set = *(uint8_t *)(uintptr_t)(bm + 0x1B3) != 0;
        else g_bt.have = false;
        static uint64_t next_blog;
        if (live && getenv("TWEWY_LOG_BATTLE") && f >= next_blog) {  // (debug) positions, every second
            next_blog = f + 20;
            Cpu sv = *c;
            c->x[0] = 0;
            guest_call(c, MAIN_BASE + 0x23BE10);  // BattlePlayer.get_GetBattlePlayer
            uint64_t pl = c->x[0];
            *c = sv;
            const float *ct = (const float *)(uintptr_t)(bm + 0x100);  // CommonTouchPosition
            char buf[400] = "";
            // (BUG-090: snprintf returns the length it WOULD have written, so a running total can reach or pass
            // sizeof buf and make the next `sizeof buf - n` a huge size_t -> OOB stack write. DIAGAPP appends only
            // while 0 <= n < sizeof buf and pins n to the last writable byte otherwise; snprintf always NUL-
            // terminates, so the LOG below prints the truncated line instead of smashing the stack.)
#define DIAGAPP(...) do { \
                if (n >= 0 && n < (int)sizeof buf) { \
                    int w_ = snprintf(buf + n, sizeof buf - (size_t)n, __VA_ARGS__); \
                    n = (w_ < 0 || (size_t)n + (size_t)w_ >= sizeof buf) ? (int)sizeof buf - 1 : n + w_; \
                } \
            } while (0)
            extern int touch_debug_last(int *x, int *y);
            int fx = -1, fy = -1, fd = touch_debug_last(&fx, &fy);
            int n = snprintf(buf, sizeof buf, "[twewy] battle: finger %s %d,%d stick %d,%d | game touch %.1f,%.1f |",
                             fd ? "down" : "up", fx, fy, g_stick_lx, g_stick_ly, ct[0], ct[1]);
            if (pl >= GUEST_LO && pl < GUEST_HI) {
                const float *sp = (const float *)(uintptr_t)(pl + 0xd4);
                DIAGAPP(" neku %.1f,%.1f", sp[0], sp[1]);
                uint64_t bt = *(uint64_t *)(uintptr_t)(pl + 0x180);  // BattlePlayer.mBattleTouch
                if (bt >= GUEST_LO && bt < GUEST_HI) {
                    const float *tp = (const float *)(uintptr_t)(bt + 0x50), *ts = (const float *)(uintptr_t)(bt + 0x98);
                    DIAGAPP(" bt pos %.1f,%.1f toscreen %.1f,%.1f", tp[0], tp[1], ts[0], ts[1]);
                }
                uint64_t cam = *(uint64_t *)(uintptr_t)(pl + 0x128);  // BattlePlayer.BattleCameraObject
                if (cam >= GUEST_LO && cam < GUEST_HI) {
                    const float *cp = (const float *)(uintptr_t)(cam + 0x84), *rc = (const float *)(uintptr_t)(cam + 0x74);
                    DIAGAPP(" cam %.1f,%.1f rect %.1f,%.1f %.1fx%.1f", cp[0], cp[1], rc[0], rc[1], rc[2], rc[3]);
                }
            }
            uint64_t el = *(uint64_t *)(uintptr_t)(bm + 0x130);  // EnemyList (ArrayList: _size @0x10, _items @0x18)
            if (el >= GUEST_LO && el < GUEST_HI) {
                uint64_t items = *(uint64_t *)(uintptr_t)(el + 0x18);
                int32_t cnt = *(int32_t *)(uintptr_t)(el + 0x10);
                DIAGAPP(" enemies %d:", cnt);
                for (int k = 0; k < cnt && k < 5 && items >= GUEST_LO && items < GUEST_HI; k++) {
                    uint64_t e = *(uint64_t *)(uintptr_t)(items + 0x20 + 8 * k);
                    if (e < GUEST_LO || e >= GUEST_HI) continue;
                    const float *ep = (const float *)(uintptr_t)(e + 0xd4);
                    DIAGAPP(" %.1f,%.1f", ep[0], ep[1]);
                }
            }
            {   // BattleManager.DebugStateString (@0x18, a System.String: length @0x10, UTF-16 @0x14)
                uint64_t ds = *(uint64_t *)(uintptr_t)(bm + 0x18);
                if (ds >= GUEST_LO && ds < GUEST_HI) {
                    int32_t len = *(int32_t *)(uintptr_t)(ds + 0x10);
                    const uint16_t *u = (const uint16_t *)(uintptr_t)(ds + 0x14);
                    DIAGAPP(" state \"");
                    for (int k = 0; k < len && k < 40 && n >= 0 && n < (int)sizeof buf - 4; k++) buf[n++] = u[k] < 128 ? (char)u[k] : '?';
                    DIAGAPP("\"");
                }
            }
            LOG("%s\n", buf);
#undef DIAGAPP
        }
        g_battle_live = live;
    }
    {
        Cpu sv = *c;
        c->x[0] = 0;
        guest_call(c, MAIN_BASE + 0x36F210);  // FieldScan.get_instance
        uint64_t fs = c->x[0];
        bool scan = false;
        if (fs >= GUEST_LO && fs < GUEST_HI) {  // its state's name (FieldScan.mStateFunc @0x48 -> StateFuncs.GetStateName)
            uint64_t sf = *(uint64_t *)(uintptr_t)(fs + 0x48);
            char name[24] = "";
            if (sf >= GUEST_LO && sf < GUEST_HI) {
                c->x[0] = sf, c->x[1] = 0;
                guest_call(c, MAIN_BASE + 0x702bcc);
                uint64_t str = c->x[0];
                if (str >= GUEST_LO && str < GUEST_HI) {
                    int32_t n = *(int32_t *)(uintptr_t)(str + 0x10);
                    const uint16_t *u = (const uint16_t *)(uintptr_t)(str + 0x14);
                    for (int k = 0; k < n && k < 23; k++) name[k] = u[k] < 128 ? (char)u[k] : '?';
                }
            }
            static char last[24];
            if (strcmp(name, last)) { LOG("[twewy] scan state \"%s\"\n", name); snprintf(last, sizeof last, "%s", name); }
            // (R1, BUG-011: the battle sequence - Encount/UpDownEffect/ToBattle - is the game's own transition to the
            // battle: the talk paths below honour g_scan_seq - a stray A there opens the partner dialog over the
            // ToBattle wait (the mode-2 log's "field: A talks (partner)" artifact) and pollutes the window. The
            // scan-tap does NOT: Encount IS the chain window, a Noise tapped now joins the chain (BUG-004 - the
            // R1 lock that swallowed it broke chaining). And no mid-burst zeroing either (pre-R1): a burst runs
            // to completion - id 7 then id 8 - so the next burst's id 7 is new to fill_state (Start attribute,
            // touch.c) and the chain tap registers game-side; zeroing at t<=4 dangles id 7 down, the next burst
            // re-sends it, was=true, no Start: swallowed. Cleared when the state leaves the set. No guest
            // behaviour change.)
            {
                bool seq = !strcmp(name, "Encount") || !strcmp(name, "UpDownEffect") || !strcmp(name, "ToBattle");
                if (seq && !g_scan_seq) {
                    g_scan_seq = true;
                    LOG("[twewy] scan: battle sequence \"%s\" - talk gated (BUG-004: scan-taps still chain)\n", name);
                } else if (!seq && g_scan_seq) {
                    g_scan_seq = false;
                    g_tb_t0 = 0;  // (re-arm the R3 window for the next sequence)
                }
                if (!strcmp(name, "ToBattle") && !g_tb_t0) g_tb_t0 = renderer_present_count();
            }
            scan = !strcmp(name, "Wide") || !strcmp(name, "BgAlpha") || !strcmp(name, "Detail");  // (the scan: Detail = people to touch)
            // (2026-12-01) and the encounter's start ("Encount": the first Noise tapped, the others still there): a Noise tapped
            // now joins the chain (Day 7's Hachiko wall wants a three-round chain). Only Noise are targets then.
            g_scan_encount = !strcmp(name, "Encount");
            if (!g_scan_encount) g_enc_armed = false;  // (each chain window starts with no Noise picked)
            scan = scan || g_scan_encount;
            const char *fscan = getenv("TWEWY_TEST_FORCE_SCAN");
            const bool force_scan = fscan && fscan[0] == '1' && fscan[1] == 0;  // (BUG-091: fail closed - only an explicit "1" arms the hook; "0" / "" mean off)
            if (getenv("TWEWY_LOG_SCAN") || force_scan) {  // (T3-reach DIAG + forcing hook: once a second, outside the scan gate - the DIAG lines themselves stay behind TWEWY_LOG_SCAN)
                static uint64_t ldiag_t;
                uint64_t pf = renderer_present_count();
                if (pf / 60 != ldiag_t) {
                    ldiag_t = pf / 60;
                    c->x[0] = fs, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x38FCE4);  // FieldScan.Seq_Fld_scanMode
                    int dmode = (int)(uint32_t)c->x[0];
                    c->x[0] = fs, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x38FA8C);  // FieldScan.Seq_Fld_IsWideState
                    int dwide = (int)(c->x[0] & 1);
                    c->x[0] = fs, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x38A5C4);  // FieldScan.IsSetupEnd
                    int dsetup = (int)(c->x[0] & 1);
                    c->x[0] = fs, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x38A64C);  // FieldScan.IsNoiseAppearEnable
                    int dappear = (int)(c->x[0] & 1);
                    c->x[0] = 0, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x36E468);  // FieldNSymbolMgr.get_instance
                    uint64_t dmgr = c->x[0];
#define DGPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
                    uint64_t dhdl = DGPTR(dmgr) ? *(uint64_t *)(uintptr_t)(dmgr + 0x28) : 0;  // (its mHdl @0x28: the symbol pool)
                    uint64_t dhn = DGPTR(dhdl) ? *(uint64_t *)(uintptr_t)(dhdl + 0x18) : 0;    // (@0x18: the pool's CAPACITY - 128, not a live count)
                    // (T3-reach pass 3: the manager's OWN state machine - its StateFuncs at +0x18 (FieldNSymbolMgr$$Update
                    // tail-calls StateFuncs$$Update([this+0x18], 0), and State_Setup calls StateFuncs$$SetState with the same),
                    // the +0x34 field its Update gates the symbol loop on (< 1: no updates at all), the LIVE Noise count -
                    // a slot is in use when its state object @0x18 is set and its position @0x38 is not 0 - and Neku's
                    // position (the head screen position the talk lines log, kept each field frame))
                    char dnm[24] = "";
                    uint64_t dnf = DGPTR(dmgr) ? *(uint64_t *)(uintptr_t)(dmgr + 0x18) : 0;
                    if (DGPTR(dnf)) {
                        c->x[0] = dnf, c->x[1] = 0;
                        guest_call(c, MAIN_BASE + 0x702bcc);  // StateFuncs.GetStateName
                        uint64_t dstr = c->x[0];
                        if (DGPTR(dstr)) {
                            int32_t dnl = *(int32_t *)(uintptr_t)(dstr + 0x10);
                            const uint16_t *dnu = (const uint16_t *)(uintptr_t)(dstr + 0x14);
                            for (int k = 0; k < dnl && k < 23; k++) dnm[k] = dnu[k] < 128 ? (char)dnu[k] : '?';
                        }
                    }
                    int dlive = 0, dslots = 0;
                    float dpx[3] = { 0, 0, 0 }, dpy[3] = { 0, 0, 0 };
                    if (DGPTR(dhdl)) {
                        for (uint64_t k = 0; k < dhn && k < 128; k++) {
                            uint64_t sy = *(uint64_t *)(uintptr_t)(dhdl + 0x20 + k * 8);
                            if (!DGPTR(sy)) continue;
                            dslots++;
                            if (!DGPTR(*(uint64_t *)(uintptr_t)(sy + 0x18))) continue;  // (no state object: the slot is free)
                            float px = *(float *)(uintptr_t)(sy + 0x38), py = *(float *)(uintptr_t)(sy + 0x3c);
                            if (px == 0 && py == 0) continue;
                            if (dlive < 3) { dpx[dlive] = px; dpy[dlive] = py; }
                            dlive++;
                        }
                    }
                    // (T3-reach forcing hook - RCA fieldnsymbol-rca.md §4: the manager's stuck boot signature - state
                    // "Ready", the Update-gate field +0x34 == 0, no live symbols - means the game's Noise-spawn loop
                    // never ran (its Update gates the whole symbol loop on +0x34 >= 1). Fire the game's own
                    // field-scan-start, FieldScan.DoStart(instance, 0) - the exact call FM$$State_Main makes at
                    // 0xe191b0, which bypasses both FM-internal gates - ONCE per field: it replays the natural
                    // sequence (mgr Entry, AddNSymbolS per symbol of the field's table, FieldScan state advance).
                    // The once-flag re-arms whenever the signature drops (a field exit zeroes +0x34, so the
                    // signature naturally re-holds per field). NEVER fire unconditionally: DoStart advances
                    // FieldScan's own state (RCA §5.1). Test entry point: inert unless TWEWY_TEST_FORCE_SCAN=1, BUG-091.)
                    if (force_scan) {
                        static bool g_force_armed = true;
                        bool stuck = DGPTR(dmgr) && !strcmp(dnm, "Ready") &&
                                     *(int32_t *)(uintptr_t)(dmgr + 0x34) == 0 && dlive == 0;
                        if (stuck && g_force_armed) {
                            LOG("[twewy] FORCE_SCAN: nsmgr stuck (Ready, n34=0, live=0) - FieldScan.DoStart(instance, 0)\n");
                            c->x[0] = fs, c->x[1] = 0;
                            guest_call(c, MAIN_BASE + 0x38A6D4);  // FieldScan.DoStart
                            g_force_armed = false;
                        } else if (!stuck) {
                            g_force_armed = true;  // (re-arm: the signature is gone - forced, or a new field is stuck again)
                        }
                    }
                    if (getenv("TWEWY_LOG_SCAN")) {
                        char dbuf[640];
                        int dn = snprintf(dbuf, sizeof dbuf,
                            "[twewy] DIAG scan \"%s\" mode %d wide %d setup-end %d appear %d nsym %llu nsmgr \"%s\" n34 %d live %d slots %d neku %.0f,%.0f",
                            name, dmode, dwide, dsetup, dappear, (unsigned long long)dhn, dnm,
                            DGPTR(dmgr) ? *(int32_t *)(uintptr_t)(dmgr + 0x34) : -1, dlive, dslots, g_neku_hx, g_neku_hy);
                        for (int k = 0; k < 3 && k < dlive; k++) dn += snprintf(dbuf + dn, sizeof dbuf - dn, " n%d %.0f,%.0f", k, dpx[k], dpy[k]);
                        LOG("%s\n", dbuf);
                    }
                    // (R5, BUG-011 experiment: force the battle-load trigger. R3 verdict (b): during ToBattle the
                    // global BattleParam is VALID (id 1) but FieldManager never leaves "Main" and BattleManager
                    // stays NULL - the event-side scheduling never fires for an unscripted Noise. Disasm of
                    // EventManager$$Seq_Fld_SetToBattle (0x171274, the event-side trigger): static, takes the
                    // battle id in w1 (callers: the 0xf8xxx field-sequence dispatcher passes 0xE, the map-jump
                    // path passes -2). Arg 1 - the id FieldScan$$State_UpDownEffect itself passes to
                    // CreateGlobalToBattleParam @0x38f3d8, and the id R3 read back - needs no special switch
                    // arm: it falls straight through to the epilogue, which sets FieldParam.set_ToBattle(1),
                    // ResetGlobalFlg(8), IsTutorialBattle=0, bp.Field=s_GetFldToBattle(), bp.Luck, SetBattleFlag(1)
                    // and tail-calls CreateGlobalToBattleParam(0, 1, 0). No event/sequence object is required,
                    // so the fabricated Noise CAN supply the call. Fire ONCE, early in ToBattle (the R3 window).
                    // Inert unless TWEWY_TEST_FORCE_BATTLE=1.)
                    const char *fba = getenv("TWEWY_TEST_FORCE_BATTLE");
                    if (fba && fba[0] == '1' && fba[1] == 0) {  // (BUG-091: fail closed - only an explicit "1" arms the hook; "0" / "" mean off)
                        static bool g_fb_fired = false;
                        if (!g_fb_fired && !strcmp(name, "ToBattle") && g_tb_t0 && pf - g_tb_t0 < 600) {
                            g_fb_fired = true;
                            LOG("[twewy] FORCE_BATTLE: scan state ToBattle - EventManager.Seq_Fld_SetToBattle(0, 1, 0)\n");
                            c->x[0] = 0, c->x[1] = 1, c->x[2] = 0;
                            guest_call(c, MAIN_BASE + 0x171274);  // EventManager.Seq_Fld_SetToBattle
                            LOG("[twewy] FORCE_BATTLE: returned, x0=0x%llx\n", (unsigned long long)c->x[0]);
                        }
                    }
                    // (R3, BUG-011: the mode-2 live read - while the scan waits in ToBattle (first ~10 s), once a
                    // second: (i) FieldManager's state (its StateFuncs at +0x18 - FieldManager$$Update tail-calls
                    // StateFuncs$$Update([this+0x18])), (ii) the global BattleParam CreateGlobalToBattleParam writes
                    // into - BattleParam$$get_GetBattleParam returns the class's static field 0, the same slot
                    // CreateGlobalToBattleParam initialises (+0x14 = its ID, +0x18 = its field, +0x20 = what it
                    // stores as 0x42), (iii) the BattleManager ptr + its +0x30 flags (the battle:live read above).
                    // NULL/zero params say "the fabricated Noise has no battle assignment"; params set + a FieldManager
                    // state that never fades say "valid but unscheduled". TWEWY_LOG_SCAN-gated; inert in production.)
                    if (getenv("TWEWY_LOG_SCAN") && g_tb_t0 && pf - g_tb_t0 < 600) {
                        c->x[0] = 0, c->x[1] = 0;
                        guest_call(c, MAIN_BASE + 0xdfced8);  // FieldManager.get_instance
                        uint64_t rfm = c->x[0];
                        char rfn[24] = "";
                        uint64_t rfs = DGPTR(rfm) ? *(uint64_t *)(uintptr_t)(rfm + 0x18) : 0;
                        if (DGPTR(rfs)) {
                            c->x[0] = rfs, c->x[1] = 0;
                            guest_call(c, MAIN_BASE + 0x702bcc);  // StateFuncs.GetStateName
                            uint64_t rrs = c->x[0];
                            if (DGPTR(rrs)) {
                                int32_t rnl = *(int32_t *)(uintptr_t)(rrs + 0x10);
                                const uint16_t *rnu = (const uint16_t *)(uintptr_t)(rrs + 0x14);
                                for (int k = 0; k < rnl && k < 23; k++) rfn[k] = rnu[k] < 128 ? (char)rnu[k] : '?';
                            }
                        }
                        c->x[0] = 0, c->x[1] = 0;
                        guest_call(c, MAIN_BASE + 0x23cb04);  // BattleParam.get_GetBattleParam (the global param)
                        uint64_t rbp = c->x[0];
                        int32_t rpid = -1, rpfl = -1, rpm = -1;
                        if (DGPTR(rbp)) {
                            rpid = *(int32_t *)(uintptr_t)(rbp + 0x14);
                            rpfl = *(int32_t *)(uintptr_t)(rbp + 0x18);
                            rpm = *(int32_t *)(uintptr_t)(rbp + 0x20);
                        }
                        uint64_t rbk = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29af8d8);  // BattleManager_TypeInfo
                        uint64_t rbs = DGPTR(rbk) ? *(uint64_t *)(uintptr_t)(rbk + 0xa0) : 0;
                        uint64_t rbm = DGPTR(rbs) ? *(uint64_t *)(uintptr_t)rbs : 0;
                        uint8_t rf0 = 0xff, rf1 = 0xff, rf2 = 0xff, rf3 = 0xff;
                        if (DGPTR(rbm)) {
                            const uint8_t *rfl = (const uint8_t *)(uintptr_t)(rbm + 0x30);
                            rf0 = rfl[0], rf1 = rfl[1], rf2 = rfl[2], rf3 = rfl[3];
                        }
                        LOG("[twewy] R3 ToBattle+%llus fm \"%s\" bp %s id %d field %d w20 0x%x bm %s %d,%d,%d,%d\n",
                            (unsigned long long)((pf - g_tb_t0) / 60), rfn,
                            DGPTR(rbp) ? "set" : "NULL", rpid, rpfl, (unsigned)rpm,
                            DGPTR(rbm) ? "set" : "NULL", rf0, rf1, rf2, rf3);
                        // (R6, T3-reach: WHY MapJumpDataInit stalls. State_MapJumpDataInit (0xe1bf70)
                        // returns doing NOTHING each frame until three sub-state objects report a name
                        // equal to the literal at [[0x294f080]] - the same literal FieldMap$$IsMapChangeEnd
                        // (0xe1c624) compares against, i.e. a map-change-completion gate. The three chains,
                        // straight from the disasm: 1: [0x2953c58]->[+0]->[+0xa0]->[+0] state fn @+0x238
                        // (FieldMap-ish); 2: [0x295a768]->...->[+0] @+0x28 (FieldMarker-ish); 3:
                        // [0x295a770]->...->[+8] @+0x28. Literals: k1=[[0x294f080]] (the waited-for name),
                        // k2=[[0x294f098]] (what DataInit sets the three sub-states to when the gate
                        // passes), k3=[[0x299ede0]] (what DataInit tail-calls SetState with for
                        // FieldManager's OWN state). Inert unless TWEWY_LOG_SCAN.)
                        {
#define R6RD(p) (((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7)) ? *(uint64_t *)(uintptr_t)(p) : 0)
                            uint64_t r6slot[3] = { 0x2953c58, 0x295a768, 0x295a770 };
                            uint64_t r6lit[3] = { 0x294f080, 0x294f098, 0x299ede0 };
                            uint64_t r6off[3] = { 0x238, 0x28, 0x28 };
                            char r6n[3][24] = { 0 }, r6k[3][24] = { 0 };
                            uint64_t r6q[3][4];
                            for (int k = 0; k < 3; k++) {
                                uint64_t A = R6RD(MAIN_BASE + r6slot[k]);
                                uint64_t B = R6RD(A);
                                uint64_t C = R6RD(B + 0xa0);
                                uint64_t D = R6RD(k == 2 ? C + 8 : C);
                                uint64_t E = R6RD(D + r6off[k]);
                                r6q[k][0] = A, r6q[k][1] = B, r6q[k][2] = C, r6q[k][3] = D;
                                if (E >= GUEST_LO && E < GUEST_HI) {
                                    c->x[0] = E, c->x[1] = 0;
                                    guest_call(c, MAIN_BASE + 0x702bcc);  // StateFuncs.GetStateName
                                    uint64_t rs = c->x[0];
                                    if (rs >= GUEST_LO && rs < GUEST_HI) {
                                        int32_t rl = *(int32_t *)(uintptr_t)(rs + 0x10);
                                        const uint16_t *ru = (const uint16_t *)(uintptr_t)(rs + 0x14);
                                        for (int j = 0; j < rl && j < 23; j++) r6n[k][j] = ru[j] < 128 ? (char)ru[j] : '?';
                                    }
                                }
                                uint64_t ks = R6RD(R6RD(MAIN_BASE + r6lit[k]));
                                if (ks >= GUEST_LO && ks < GUEST_HI) {
                                    int32_t rl = *(int32_t *)(uintptr_t)(ks + 0x10);
                                    const uint16_t *ru = (const uint16_t *)(uintptr_t)(ks + 0x14);
                                    for (int j = 0; j < rl && j < 23; j++) r6k[k][j] = ru[j] < 128 ? (char)ru[j] : '?';
                                }
                            }
                            LOG("[twewy] R6 ToBattle+%llus mj1 %llx/%llx/%llx/%llx \"%s\" mj2 %llx/%llx/%llx/%llx \"%s\" mj3 %llx/%llx/%llx/%llx \"%s\" k1 \"%s\" k2 \"%s\" k3 \"%s\"\n",
                                (unsigned long long)((pf - g_tb_t0) / 60),
                                (unsigned long long)r6q[0][0], (unsigned long long)r6q[0][1], (unsigned long long)r6q[0][2], (unsigned long long)r6q[0][3], r6n[0],
                                (unsigned long long)r6q[1][0], (unsigned long long)r6q[1][1], (unsigned long long)r6q[1][2], (unsigned long long)r6q[1][3], r6n[1],
                                (unsigned long long)r6q[2][0], (unsigned long long)r6q[2][1], (unsigned long long)r6q[2][2], (unsigned long long)r6q[2][3], r6n[2],
                                r6k[0], r6k[1], r6k[2]);
#undef R6RD
                        }
                    }
#undef DGPTR
                }
            }
            if (scan) {  // what the mind-read asks (FieldManager.Seq_Fld_isFld_BadgeTouch + FieldScanFukidasi.Update_Move):
                // Fire1 down, the badge not touched (FieldBadge.mIsTouch @0x30), Seq_Fld_scanMode == WIDE (1), and
                // !Seq_Fld_IsWideState - then the bubble under AppInput.get_mousePosition (twewy_mouse_pos) is read
                c->x[0] = fs, c->x[1] = 0;
                guest_call(c, MAIN_BASE + 0x38FCE4);  // FieldScan.Seq_Fld_scanMode
                int mode = (int)(uint32_t)c->x[0];
                c->x[0] = fs, c->x[1] = 0;
                guest_call(c, MAIN_BASE + 0x38FA8C);  // FieldScan.Seq_Fld_IsWideState
                int wide = (int)(c->x[0] & 1);
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
                uint64_t bk = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29b09d8);  // FieldBadge_TypeInfo
                uint64_t bst = GPTR(bk) ? *(uint64_t *)(uintptr_t)(bk + 0xa0) : 0;
                uint64_t badge = GPTR(bst) ? *(uint64_t *)(uintptr_t)bst : 0;
                int btouch = GPTR(badge) ? *(uint8_t *)(uintptr_t)(badge + 0x30) : -1;
#undef GPTR
                c->x[0] = 0, c->x[1] = 0;
                guest_call(c, MAIN_BASE + 0x38BB04);  // FieldScanFukidasi.get_instance
                uint64_t fk = c->x[0];
                int fst = fk >= GUEST_LO && fk < GUEST_HI ? *(int32_t *)(uintptr_t)(fk + 0x28) : -1;
                g_scan_mode = mode;
                int nth = 0;
                float f0[2], f1[2];
                // (Encount: the Noise only - the game's mode is 0 then, its 90-frame chain window: more symbols tapped join)
                if ((mode == 1 || g_scan_encount) && !wide && fk >= GUEST_LO && fk < GUEST_HI && screen_to_field(c, 0, 0, f0) &&
                    screen_to_field(c, 1280, 720, f1) && fabsf(f1[0] - f0[0]) > 1 && fabsf(f1[1] - f0[1]) > 1) {
                    uint64_t arr = *(uint64_t *)(uintptr_t)(fk + 0x18);
                    int cnt = *(int32_t *)(uintptr_t)(fk + 0x20);
                    uint64_t n = arr >= GUEST_LO && arr < GUEST_HI ? *(uint64_t *)(uintptr_t)(arr + 0x18) : 0;
                    for (int i = 0; i < cnt && i < (int)n && nth < MAX_THOUGHTS && !g_scan_encount; i++) {
                        uint64_t e = *(uint64_t *)(uintptr_t)(arr + 0x20 + (uint64_t)i * 8);
                        if (e < GUEST_LO || e >= GUEST_HI) break;
                        float fx = *(float *)(uintptr_t)(e + 0x20), fy = *(float *)(uintptr_t)(e + 0x24);
                        float tx = (fx - f0[0]) / (f1[0] - f0[0]) * 1280;  // (an orthographic camera: linear)
                        float ty = (fy - f0[1]) / (f1[1] - f0[1]) * 720;
                        if (tx < 40 || tx > 1240 || ty < 20 || ty > 700) continue;  // (on screen ones only)
                        g_th_i[nth] = i, g_th_x[nth] = tx, g_th_y[nth] = ty;
                        nth++;
                    }
                    // The Noise symbols too (a tap on one starts its battle): FieldNSymbolMgr (static instance) mHdl @0x28,
                    // FieldNSymbol[10]: mPos @0x38 (the field's coordinates, as the thoughts'), mStatus @0x88 (0 free).
                    // Their g_th_i is -1 - the symbol's index: A taps them (twewy_filter_buttons).
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
    // (the TypeInfo slot 0x29b07e8 stays 0 until some method initialises it: the static getter, as for the bubbles)
                    uint64_t mk = 0, mst = 0;
                    c->x[0] = 0, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x36E468);  // FieldNSymbolMgr.get_instance
                    uint64_t mgr = c->x[0];
                    uint64_t hdl = GPTR(mgr) ? *(uint64_t *)(uintptr_t)(mgr + 0x28) : 0;
                    uint64_t hn = GPTR(hdl) ? *(uint64_t *)(uintptr_t)(hdl + 0x18) : 0;
                    static int lastn = -1;
                    int seen = 0;
                    {   // (debug) TWEWY_LOG_NOISE: the whole chain, once a second
                        static uint64_t lt;
                        uint64_t pf = renderer_present_count();
                        if (getenv("TWEWY_LOG_NOISE") && pf / 60 != lt) {
                            lt = pf / 60;
                            LOG("[twewy] noise chain: typeinfo %llx statics %llx mgr %llx hdl %llx n %llu\n", (unsigned long long)mk,
                                (unsigned long long)mst, (unsigned long long)mgr, (unsigned long long)hdl, (unsigned long long)hn);
                            for (uint64_t k = 0; k < hn && k < 128; k++) {
                                uint64_t sy = *(uint64_t *)(uintptr_t)(hdl + 0x20 + k * 8);
                                if (!GPTR(sy)) continue;
                                if (*(float *)(uintptr_t)(sy + 0x38) == 0 && *(float *)(uintptr_t)(sy + 0x3c) == 0) continue;
                                LOG("[twewy]   %d: half %.1fx%.1f tbl %d argkind %d flag %#x anim %d\n", (int)k, *(float *)(uintptr_t)(sy + 0x74),
                                    *(float *)(uintptr_t)(sy + 0x78), *(int32_t *)(uintptr_t)(sy + 0x50), *(int32_t *)(uintptr_t)(sy + 0x84),
                                    *(int32_t *)(uintptr_t)(sy + 0x5c), *(int32_t *)(uintptr_t)(sy + 0x9c));
                                LOG("[twewy]   %d: %llx state %llx pos %.1f,%.1f status %d kind %d trans %llx\n", (int)k,
                                    (unsigned long long)sy, (unsigned long long)*(uint64_t *)(uintptr_t)(sy + 0x18),
                                    *(float *)(uintptr_t)(sy + 0x38), *(float *)(uintptr_t)(sy + 0x3c), *(int32_t *)(uintptr_t)(sy + 0x88),
                                    *(int32_t *)(uintptr_t)(sy + 0x80), (unsigned long long)*(uint64_t *)(uintptr_t)(sy + 0x30));
                            }
                        }
                    }
                    for (uint64_t k = 0; k < hn && k < 128 && nth < MAX_THOUGHTS; k++) {
                        uint64_t sy = *(uint64_t *)(uintptr_t)(hdl + 0x20 + k * 8);
                        if (!GPTR(sy) || !GPTR(*(uint64_t *)(uintptr_t)(sy + 0x18))) continue;  // (no state: not in use)
                        float px = *(float *)(uintptr_t)(sy + 0x38), py = *(float *)(uintptr_t)(sy + 0x3c);
                        int st = *(int32_t *)(uintptr_t)(sy + 0x88);
                        float tx = (px - f0[0]) / (f1[0] - f0[0]) * 1280, ty = (py - f0[1]) / (f1[1] - f0[1]) * 720;
                        seen++;
                        if (lastn != (int)hn * 100 + seen && getenv("TWEWY_LOG_NOISE"))
                            LOG("[twewy] scan: noise %d pos %.1f,%.1f status %d kind %d -> screen %.0f,%.0f\n", (int)k, px, py, st,
                                *(int32_t *)(uintptr_t)(sy + 0x80), tx, ty);
                        if (tx < 20 || tx > 1260 || ty < 20 || ty > 700) continue;
                        if (g_scan_encount && st != 0) continue;  // (already in the chain)
                        g_th_i[nth] = -1 - (int)k, g_th_x[nth] = tx, g_th_y[nth] = ty;
                        g_th_kind[nth] = *(int32_t *)(uintptr_t)(sy + 0x80);
                        nth++;
                    }
                    lastn = (int)hn * 100 + seen;
#undef GPTR
                }
                if (nth != g_th_n) LOG("[twewy] scan: %d thoughts / noise to pick\n", nth);
                g_th_n = nth;
                scan_cursor_frame();
                if (g_scan_dump && fk >= GUEST_LO && fk < GUEST_HI) {  // (debug, on A) the thoughts: fukidasi_tbl @0x18
                    g_scan_dump = 0;  // (ScanFukidasi[]: mPos @0x20, mDetail @0x28, mWide @0x2c, mState @0x30), cnt @0x20
                    uint64_t arr = *(uint64_t *)(uintptr_t)(fk + 0x18);
                    int cnt = *(int32_t *)(uintptr_t)(fk + 0x20), det = *(int32_t *)(uintptr_t)(fk + 0x24);
                    LOG("[twewy] scan: %d thoughts (detail %d), cursor %.0f,%.0f\n", cnt, det, g_cur_x, g_cur_y);
                    uint64_t n = arr >= GUEST_LO && arr < GUEST_HI ? *(uint64_t *)(uintptr_t)(arr + 0x18) : 0;
                    for (uint64_t i = 0; i < n && i < 40 && (int)i < cnt + 4; i++) {
                        uint64_t e = *(uint64_t *)(uintptr_t)(arr + 0x20 + i * 8);
                        if (e < GUEST_LO || e >= GUEST_HI) continue;
                        LOG("[twewy]   %d: pos %.1f,%.1f detail %d wide %d state %d\n", (int)i,
                            *(float *)(uintptr_t)(e + 0x20), *(float *)(uintptr_t)(e + 0x24), *(int32_t *)(uintptr_t)(e + 0x28),
                            *(int32_t *)(uintptr_t)(e + 0x2c), *(int32_t *)(uintptr_t)(e + 0x30));
                    }
                }
                static int lm = -9, lw = -9, lb = -9, lf = -9;
                if (mode != lm || wide != lw || btouch != lb || fst != lf)
                    LOG("[twewy] scan: mode %d wide-state %d badge-touch %d bubbles state %d\n", mode, wide, btouch, fst);
                lm = mode, lw = wide, lb = btouch, lf = fst;
                g_scan_detail = fst == 2;  // (a thought read open: B closes it as A does)
            }
        }
        *c = sv;
        if (scan != g_scan) {
            LOG("[twewy] scan: %s\n", scan ? "on (sticks move the cursor, A reads)" : "off");
            if (scan) g_cur_x = 640, g_cur_y = 360;
        }
        g_scan = scan;
        if (!scan) g_th_n = 0, g_scan_lock = -1;
    }
    {   // the talk's choices (see g_choice_live)
        Cpu sv = *c;
        c->x[0] = 0, c->x[1] = 0;
        guest_call(c, MAIN_BASE + 0x112910);  // EventChoice.get_instance
        uint64_t ec = c->x[0];
        bool live = false;
        int cnt = 0;
        if (ec >= GUEST_LO && ec < GUEST_HI && !(ec & 7)) {
            int st = *(int32_t *)(uintptr_t)(ec + 0x34);
            cnt = *(int32_t *)(uintptr_t)(ec + 0x18);
            live = (st == 1 || st == 2) && cnt > 0 && cnt <= 8;
            g_choice_top = *(int32_t *)(uintptr_t)(ec + 0x28);
        }
        if (live && !g_choice_live) {
            g_choice = 0, g_choice_set = 0;
            LOG("[twewy] choice: %d plates (d-pad picks, A decides)\n", cnt);
        }
        if (live && g_choice_set >= 0) {
            *(int32_t *)(uintptr_t)(ec + 0x2c) = g_choice_set;  // mOldPlate: the plate under the cursor
            c->x[0] = ec, c->x[1] = (uint64_t)g_choice_set;
            guest_call(c, MAIN_BASE + 0x114690);  // EventChoice.SetSelectedColor(index)
            g_choice_set = -1;
        }
        if (live && g_choice_decide) {
            *(int32_t *)(uintptr_t)(ec + 0x30) = g_choice;  // mDecide
            *(int32_t *)(uintptr_t)(ec + 0x34) = 3;         // mState = WAIT
            c->x[0] = 0, c->x[1] = 0xc4, c->x[2] = 0;
            guest_call(c, MAIN_BASE + 0x669144);  // the decide sound (as TouchCheck)
            LOG("[twewy] choice: A decides plate %d of %d\n", g_choice, cnt);
            live = false;
        }
        g_choice_decide = 0;
        g_choice_live = live, g_choice_cnt = cnt;
        *c = sv;
    }
    {   // (debug) TWEWY_LOG_POS: Neku's head on the screen (FieldPlayer.Seq_Fld_GetPlayerHeadScrPos) every 30 presented
        // frames while the field is free - for scripted runs to steer him (tests on the box)
        static int on = -1;
        if (on < 0) on = getenv("TWEWY_LOG_POS") != NULL;
        static uint64_t last;
        uint64_t pf = renderer_present_count();
        if (g_field_free) {  // (each frame: where the talk icons' A measures from)
            Cpu sv = *c;
            float x = 0, y = 0;
            c->x[0] = 0; guest_call(c, MAIN_BASE + 0x38639C);
            { uint32_t u = (uint32_t)c->v[0]; memcpy(&x, &u, 4); u = (uint32_t)c->v[1]; memcpy(&y, &u, 4); }
            *c = sv;
            g_neku_hx = x, g_neku_hy = y;
            if (on && pf / 30 != last) {
                last = pf / 30;
                LOG("[twewy] pos: %.0f,%.0f (frame %llu)\n", x, y, (unsigned long long)pf);
            }
        }
    }
#ifndef GPTR
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
#endif
    {   // the Reaper coin board (EventShinigami, Day 5 - debug: TWEWY_LOG_COIN): its state and coin
        uint64_t pf = renderer_present_count();
        Cpu sv = *c;
        guest_call(c, MAIN_BASE + 0x1736C4);  // EventShinigami.get_instance
        uint64_t es = c->x[0];
        *c = sv;
        bool live = GPTR(es) && *(uint8_t *)(uintptr_t)(es + 0x19);
        g_coin_live = live;
        if (live) {
            uint64_t coin = *(uint64_t *)(uintptr_t)(es + 0x88);
            if (GPTR(coin)) {
                const float *cp = (const float *)(uintptr_t)(coin + 0x20);
                g_coin_x = cp[0], g_coin_y = cp[1];
                g_coin_sel = *(uint8_t *)(uintptr_t)(coin + 0x44);
            }
            g_coin_seal = *(int32_t *)(uintptr_t)(es + 0x48);
            uint64_t ms = *(uint64_t *)(uintptr_t)(es + 0x68);
            static int on = -1;
            if (on < 0) on = getenv("TWEWY_LOG_COIN") != NULL;
            static uint64_t last;
            if (on && pf / 30 != last) {
                last = pf / 30;
                LOG("[twewy] coin: seal %d search %d coin %.1f,%.1f select %d touch %d onCoin %d moveflg %d fail %d | mouse %.1f,%.1f touch %d click %d\n",
                    g_coin_seal, *(int32_t *)(uintptr_t)(es + 0x40), g_coin_x, g_coin_y, g_coin_sel,
                    GPTR(coin) ? *(uint8_t *)(uintptr_t)(coin + 0x45) : -1, GPTR(coin) ? *(int32_t *)(uintptr_t)(coin + 0x40) : -1,
                    GPTR(coin) ? *(uint8_t *)(uintptr_t)(coin + 0x58) : -1, GPTR(coin) ? *(int32_t *)(uintptr_t)(coin + 0x68) : -1,
                    GPTR(ms) ? *(float *)(uintptr_t)(ms + 0x1c) : -1.0f, GPTR(ms) ? *(float *)(uintptr_t)(ms + 0x20) : -1.0f,
                    GPTR(ms) ? *(uint8_t *)(uintptr_t)(ms + 0x24) : -1, GPTR(ms) ? *(uint8_t *)(uintptr_t)(ms + 0x25) : -1);
            }
        }
    }
    {   // Hachiko's polish (EventHati, Day 2): its state and dirty spots (debug: TWEWY_LOG_HATI) - the pad rub, twewy_filter_buttons
        uint64_t pf = renderer_present_count();
        Cpu sv = *c;
        guest_call(c, MAIN_BASE + 0x11B5B8);  // EventHati.get_instance
        uint64_t eh = c->x[0];
        *c = sv;
        bool live = GPTR(eh) && *(uint8_t *)(uintptr_t)(eh + 0x19);
        g_hati_live = live;
        static int on = -1;
        if (on < 0) on = getenv("TWEWY_LOG_HATI") != NULL;
        static uint64_t last;
        if (live && on && pf / 60 != last) {
            last = pf / 60;
            uint64_t k = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29B0E10);  // DirtyHati_TypeInfo
            uint64_t st = GPTR(k) ? *(uint64_t *)(uintptr_t)(k + 0xa0) : 0;
            if (GPTR(st)) {
                uint64_t tab = *(uint64_t *)(uintptr_t)(st + 0x10);
                LOG("[twewy] hati: max %d small %.1f wide %.1f touch kind %d nowSeal %d\n", *(int32_t *)(uintptr_t)st,
                    *(float *)(uintptr_t)(st + 4), *(float *)(uintptr_t)(st + 8), *(int32_t *)(uintptr_t)(eh + 0x30),
                    *(int32_t *)(uintptr_t)(eh + 0xA4));
                if (GPTR(tab))
                    for (uint32_t i = 0; i < *(uint32_t *)(uintptr_t)(tab + 0x18) && i < 16; i++) {
                        uint64_t h = *(uint64_t *)(uintptr_t)(tab + 0x20 + 8 * i);
                        if (GPTR(h)) LOG("[twewy] hati: hit %u at %.1f,%.1f r %.1f\n", i, *(float *)(uintptr_t)(h + 0x10),
                                         *(float *)(uintptr_t)(h + 0x14), *(float *)(uintptr_t)(h + 0x18));
                    }
            }
            for (int i = 0; i < 14; i++) {  // (DirtyHati.getLocalHit(i): a SetHit cx @0x10, cy @0x14, r @0x18)
                Cpu s2 = *c;
                c->x[0] = (uint64_t)i, c->x[1] = 0;
                guest_call(c, MAIN_BASE + 0x41D684);
                uint64_t h = c->x[0];
                *c = s2;
                if (GPTR(h)) LOG("[twewy] hati: local hit %d at %.1f,%.1f r %.1f\n", i, *(float *)(uintptr_t)(h + 0x10),
                                 *(float *)(uintptr_t)(h + 0x14), *(float *)(uintptr_t)(h + 0x18));
            }
            uint64_t hs = *(uint64_t *)(uintptr_t)(eh + 0x58);
            if (GPTR(hs))
                for (uint32_t i = 0; i < *(uint32_t *)(uintptr_t)(hs + 0x18) && i < 16; i++) {
                    uint64_t h = *(uint64_t *)(uintptr_t)(hs + 0x20 + 8 * i);
                    if (GPTR(h)) LOG("[twewy] hati: dirty %u num %d priority %.1f invalid %d\n", i, *(int32_t *)(uintptr_t)(h + 0x18),
                                     *(float *)(uintptr_t)(h + 0x1C), *(uint8_t *)(uintptr_t)(h + 0x30));
                }
        }
    }
    {   // (debug) TWEWY_LOG_TICON: the field's talk icons up (FieldTalkIcon.get_instance -> mTalkIconList), every 60 frames
        static int on = -1;
        if (on < 0) on = getenv("TWEWY_LOG_TICON") != NULL;
        uint64_t pf = renderer_present_count();
        static uint64_t last;
        if (on && g_field_free && pf / 60 != last) {
            last = pf / 60;
            Cpu sv = *c;
            guest_call(c, MAIN_BASE + 0x37AA28);
            uint64_t ti = c->x[0];
            *c = sv;
            uint64_t list = ti >= GUEST_LO && ti < GUEST_HI ? *(uint64_t *)(uintptr_t)(ti + 0x18) : 0;
            if (list >= GUEST_LO && list < GUEST_HI) {
                uint32_t n = *(uint32_t *)(uintptr_t)(list + 0x18);
                for (uint32_t i = 0; i < n && i < 32; i++) {
                    uint64_t ic = *(uint64_t *)(uintptr_t)(list + 0x20 + 8 * i);
                    if (ic < GUEST_LO || ic >= GUEST_HI) continue;
                    int st = *(int32_t *)(uintptr_t)(ic + 0x28);
                    if (!st) continue;
                    const float *ps = (const float *)(uintptr_t)(ic + 0x18);
                    uint64_t sp = *(uint64_t *)(uintptr_t)(ic + 0x10);
                    LOG("[twewy] talk icon %u up: state %d anim %d pos %.1f,%.1f add %.1f sprite %llx (Neku head %.0f,%.0f)\n", i, st,
                        *(int32_t *)(uintptr_t)(ic + 0x24), ps[0], ps[1], *(float *)(uintptr_t)(ic + 0x20), (unsigned long long)sp,
                        g_neku_hx, g_neku_hy);
                }
            }
        }
    }
    {   // (debug) TWEWY_LOG_TIME: Unity's Time.deltaTime / unscaledDeltaTime / frameCount, every 120 presented frames
        static int on = -1;
        if (on < 0) on = getenv("TWEWY_LOG_TIME") != NULL;
        static uint64_t last;
        uint64_t pf = renderer_present_count();
        if (on && pf / 120 != last) {
            last = pf / 120;
            Cpu sv = *c;
            float dt = 0, udt = 0;
            c->x[0] = 0; guest_call(c, MAIN_BASE + 0xD571BC); { uint32_t u = (uint32_t)c->v[0]; memcpy(&dt, &u, 4); }
            c->x[0] = 0; guest_call(c, MAIN_BASE + 0xD5725C); { uint32_t u = (uint32_t)c->v[0]; memcpy(&udt, &u, 4); }
            c->x[0] = 0; guest_call(c, MAIN_BASE + 0xD572AC); int fc = (int)c->x[0];
            *c = sv;
            LOG("[twewy] time: deltaTime %.4f unscaled %.4f frameCount %d (presented %llu)\n", dt, udt, fc, (unsigned long long)pf);
        }
    }
    {   // (debug) the TIPS tutorial (TutorialManager.mInstance, static via TutorialManager_TypeInfo): its icons
#define GPTR(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
        uint64_t tk = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x29b0998);
        uint64_t ts = GPTR(tk) ? *(uint64_t *)(uintptr_t)(tk + 0xa0) : 0;
        uint64_t tm = GPTR(ts) ? *(uint64_t *)(uintptr_t)ts : 0;
        static uint64_t last_sig;
        // (a TIPS that ended is a destroyed MonoBehaviour - native object UnityEngine.Object.m_CachedPtr @0x10 gone - which
        // the static still names: the titles TIPS stayed TouchCheck, its next icon shown, and took A from the titles
        // menu - NEW GAME unreachable, 2026-12-05)
        bool tm_alive = GPTR(tm) && *(uint64_t *)(uintptr_t)(tm + 0x10);
        {
            static uint64_t logged_tm;
            if (GPTR(tm) && !tm_alive && logged_tm != tm) { logged_tm = tm; LOG("[twewy] tutorial: %llx destroyed - no TIPS\n", (unsigned long long)tm); }
        }
        if (tm_alive) {
            uint64_t icons = *(uint64_t *)(uintptr_t)(tm + 0x68);
            int cur = *(int32_t *)(uintptr_t)(tm + 0xc8), max = *(int32_t *)(uintptr_t)(tm + 0xcc);
            uint64_t sig = tm ^ ((uint64_t)cur << 40) ^ ((uint64_t)max << 48);
            int n = GPTR(icons) ? (int)*(uint64_t *)(uintptr_t)(icons + 0x18) : 0;
            for (int i = 0; i < n && i < 8; i++) {
                uint64_t ic = *(uint64_t *)(uintptr_t)(icons + 0x20 + 8 * i);
                if (!GPTR(ic)) continue;
                uint64_t spr = *(uint64_t *)(uintptr_t)(ic + 0x10);
                int hid = GPTR(spr) ? *(uint8_t *)(uintptr_t)(spr + 0x198) : -1;
                sig = sig * 31 + (uint64_t)hid + ((uint64_t)*(uint8_t *)(uintptr_t)(ic + 0x3c) << 8);
            }
            {   // (the icons for A / B: icon 0 next / OK, icon 1 back)
                bool hn = false, hb = false;
                for (int i = 0; i < n && i < 2; i++) {
                    uint64_t ic = *(uint64_t *)(uintptr_t)(icons + 0x20 + 8 * i);
                    if (!GPTR(ic)) continue;
                    uint64_t spr = *(uint64_t *)(uintptr_t)(ic + 0x10);
                    bool shown = GPTR(spr) && !*(uint8_t *)(uintptr_t)(spr + 0x198) && *(float *)(uintptr_t)(spr + 0x68) > 0.05f;
                    const float *sp = (const float *)(uintptr_t)(ic + 0x20);
                    float tx = 640 + sp[0] * 1.29f, ty = 360 + sp[1] * 1.29f;
                    if (!shown || tx < 0 || tx > 1280 || ty < 0 || ty > 720) continue;
                    bool back = *(uint8_t *)(uintptr_t)(ic + 0x3e) != 0;
                    if (back) g_tut_back[0] = tx, g_tut_back[1] = ty, hb = true;
                    else g_tut_next[0] = tx, g_tut_next[1] = ty, hn = true;
                }
                g_tut_has_next = hn, g_tut_has_back = hb;
                g_tut_live = hn || hb;
            }
            {   // (its state's name: TutorialManager.mStateFunc @0xa0 -> StateFuncs.GetStateName)
                uint64_t sf = *(uint64_t *)(uintptr_t)(tm + 0xa0);
                char name[32] = "";
                if (GPTR(sf)) {
                    Cpu sv = *c;
                    c->x[0] = sf, c->x[1] = 0;
                    guest_call(c, MAIN_BASE + 0x702bcc);
                    uint64_t str = c->x[0];
                    *c = sv;
                    if (GPTR(str)) {
                        int32_t ln = *(int32_t *)(uintptr_t)(str + 0x10);
                        const uint16_t *u = (const uint16_t *)(uintptr_t)(str + 0x14);
                        for (int k = 0; k < ln && k < 31; k++) name[k] = u[k] < 128 ? (char)u[k] : '?';
                    }
                }
                {   // (debug) isTouched @0x10c, mTouchPosition @0x30, the AppInput static byte the touch check branches on
                    static int lt = -1; static float lx, ly;
                    int it = *(uint8_t *)(uintptr_t)(tm + 0x10c);
                    const float *tp = (const float *)(uintptr_t)(tm + 0x30);
                    uint64_t ak = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x2953c88);  // (the class TouchCheck reads @0xa0 -> +0xc)
                    uint64_t aks = GPTR(ak) ? *(uint64_t *)(uintptr_t)ak : 0;
                    uint64_t ast = GPTR(aks) ? *(uint64_t *)(uintptr_t)(aks + 0xa0) : 0;
                    int flag = GPTR(ast) ? *(uint8_t *)(uintptr_t)(ast + 0xc) : -1;
                    if (it != lt || tp[0] != lx || tp[1] != ly)
                        LOG("[twewy] tutorial touch: isTouched %d pos %.1f,%.1f static flag %d (page %d)\n", it, tp[0], tp[1], flag, cur);
                    lt = it, lx = tp[0], ly = tp[1];
                }
                // (the title's tutorial only - TutorialManager.mIsTitleTutorial, static @0x8: a battle's TIPS
                // (mGraphicNumber 1, page 0) passed this test too, and the shortcut left them stuck in "Fade")
                g_tut_pointer_page = cur + *(int32_t *)(uintptr_t)(tm + 0x5c) == 1 && GPTR(ts) && *(uint8_t *)(uintptr_t)(ts + 0x8);
                if (g_tut_advance) {
                    g_tut_advance = 0;
                    uint64_t slot = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x2954b68);  // ("Fade": the next page's)
                    uint64_t st = GPTR(slot) ? *(uint64_t *)(uintptr_t)slot : 0;
                    if (g_tut_pointer_page && !strcmp(name, "TouchCheck") && GPTR(st) && GPTR(sf)) {
                        *(int32_t *)(uintptr_t)(tm + 0xc8) = cur + 1;
                        *(uint8_t *)(uintptr_t)(tm + 0x10c) = 0;
                        Cpu sv = *c;
                        c->x[0] = sf, c->x[1] = st, c->x[2] = 0;
                        guest_call(c, MAIN_BASE + 0x6e67d8);  // StateFuncs.SetState
                        *c = sv;
                        // and the Joy-Con description counts as seen (Global.set_IsForceJoyConDescription(false), as its
                        // End does): the pages after it (the gyro, the strap notice) went back to the title, which - the
                        // flag still set - answered the title's press-a-button prompt with these TIPS again, endlessly
                        c->x[0] = 0, c->x[1] = 0;
                        guest_call(c, MAIN_BASE + 0x3A7D18);
                        *c = sv;
                        LOG("[twewy] tutorial: A passes the Joy-Con pointer page (Joy-Con description seen)\n");
                    }
                }
                // The title's TIPS (a new game: two ways to play, the strap notice, pointing the Joy-Con at the centre):
                // the game shows them while Global.IsForceJoyConDescription is set, and clears it only at the pointer
                // step's own end - which the pad never reaches here (2026-12-05: the pointer step drawn on the strap
                // page, page + graphic 2, not 1 - the shortcut above missed it). The TIPS ended, the title showed
                // its press-a-button prompt, and any button brought the TIPS back, endlessly. Cleared once a title TIPS takes
                // presses: these pages run on, the title then goes on to the game.
                {
                    static uint64_t cleared_tm;
                    if (GPTR(ts) && *(uint8_t *)(uintptr_t)(ts + 0x8) && tm != cleared_tm && !strcmp(name, "TouchCheck")) {
                        cleared_tm = tm;
                        Cpu sv = *c;
                        c->x[0] = 0, c->x[1] = 0;
                        guest_call(c, MAIN_BASE + 0x3A7D18);  // Global.set_IsForceJoyConDescription(false)
                        *c = sv;
                        LOG("[twewy] tutorial: title TIPS - the Joy-Con description counts as seen\n");
                    }
                }
                if (strcmp(name, "TouchCheck")) g_tut_live = false;  // (its icons take presses only then; after its
                                                                   // end the object stays, icons "shown")
                // A page waiting for a touch with neither icon shown (Tin Pin Slammer's rules, page 2 of 2: both hidden,
                // the page closes on a touch anywhere - a player stuck there 2026-12-05, A did nothing): A taps where the
                // next / OK icon sits, B too
                else if (!g_tut_live) {
                    g_tut_next[0] = 640 + 347 * 1.29f, g_tut_next[1] = 360 + 240 * 1.29f;
                    g_tut_back[0] = g_tut_next[0], g_tut_back[1] = g_tut_next[1];
                    g_tut_has_next = g_tut_has_back = true;
                    g_tut_live = true;
                    static int nlog;
                    if (nlog++ < 20) LOG("[twewy] tutorial: page %d waits for a touch, no icon shown - A / B tap it\n", cur);
                }
                static char lastn[32];
                if (strcmp(name, lastn)) { LOG("[twewy] tutorial state \"%s\" (page %d)\n", name, cur); snprintf(lastn, sizeof lastn, "%s", name); }
            }
            if (sig != last_sig) {
                last_sig = sig;
                LOG("[twewy] tutorial: page %d of %d, handheld %d show-hand %d, %d icons\n", cur, max,
                    *(uint8_t *)(uintptr_t)(tm + 0x58), *(uint8_t *)(uintptr_t)(tm + 0x51), n);
                for (int i = 0; i < n && i < 8; i++) {
                    uint64_t ic = *(uint64_t *)(uintptr_t)(icons + 0x20 + 8 * i);
                    if (!GPTR(ic)) continue;
                    const float *sp = (const float *)(uintptr_t)(ic + 0x20);
                    uint64_t spr = *(uint64_t *)(uintptr_t)(ic + 0x10);
                    LOG("[twewy]   icon %d: pos %.1f,%.1f size %.0fx%.0f ok %d first %d back %d hidden %d alpha %.2f\n", i,
                        sp[0], sp[1], *(float *)(uintptr_t)(ic + 0x30), *(float *)(uintptr_t)(ic + 0x34),
                        *(uint8_t *)(uintptr_t)(ic + 0x3c), *(uint8_t *)(uintptr_t)(ic + 0x3d), *(uint8_t *)(uintptr_t)(ic + 0x3e),
                        GPTR(spr) ? *(uint8_t *)(uintptr_t)(spr + 0x198) : -1, GPTR(spr) ? *(float *)(uintptr_t)(spr + 0x68) : -1.0f);
                }
            }
        } else last_sig = 0, g_tut_live = false;
#undef GPTR
    }
    {   // (debug) TWEWY_LOG_MOUSE: Unity's Input.GetMouseButton(0) and the touch count, on change
        static int on = -1;
        if (on < 0) on = getenv("TWEWY_LOG_MOUSE") != NULL;
        if (on) {
            Cpu sv = *c;
            c->x[0] = 0, c->x[1] = 0;
            guest_call(c, MAIN_BASE + 0xCF5840);  // UnityEngine.Input.GetMouseButton(0)
            int mb = (int)(c->x[0] & 1);
            c->x[0] = 0, c->x[1] = 0;
            guest_call(c, MAIN_BASE + 0x7B883C);  // AppInput.get_touchCount
            int tc = (int)(int32_t)c->x[0];
            *c = sv;
            static int lmb = -1, ltc = -1;
            if (mb != lmb || tc != ltc) LOG("[twewy] mouse button %d touch count %d (frame %llu)\n", mb, tc, (unsigned long long)renderer_present_count());
            lmb = mb, ltc = tc;
        }
    }
    {   // (the movies: a frame held for its time - runtime/hle/movie.c)
        extern void movie_frame_tick(Cpu *c);
        Cpu sv = *c;
        movie_frame_tick(c);
        *c = sv;
    }
    if (free_ != g_field_free) LOG("[twewy] field: %s\n", free_ ? "walking (game controls)" : "not walking (menu layer)");
    g_field_free = free_;
}

// Talking in the field: FieldPlayer / FieldPartner.IsTalkTouch - the bubble's icon (an index, -1 = none) and its sprite,
// whose button the game asks whether it was touched (SpriteEx2.get_Button, then the SpriteButton check at 0x6ed5b8).
// A while walking the field with a bubble up talks (twewy_filter_buttons takes that A from the game): Neku's "..." -
// the opening's next step - and the partner's, without aiming at them.
static uint64_t g_talk_seen;  // presented frame a bubble was last up
static uint64_t g_talk_a;     // presented frame A asked to talk (0: not asked)
static uint64_t g_talk_seen_who[2];  // (when Neku's [0] / the partner's [1] bubble was last up)
static int g_talk_a_who;      // (whose bubble that press talks to: A Neku's when his is up - his "!!" at Hachiko's statue,
                              // Day 2, where A went to Shiki's hint - else the partner's; Y the partner's)
static void talk_touch(Cpu *c, int icon_off, int sprite_off, const char *who) {
    uint64_t obj = c->x[0], f = renderer_present_count();
    if (*(int32_t *)(uintptr_t)(obj + icon_off) == -1) { c->x[0] = 0; return; }
    int w = icon_off == 0x4c ? 0 : 1;
    if (f - g_talk_seen_who[w] > 30)
        LOG("[twewy] field: %s's talk bubble up (icon %d)\n", who, *(int32_t *)(uintptr_t)(obj + icon_off));
    g_talk_seen = f, g_talk_seen_who[w] = f;
    if (g_talk_a && f - g_talk_a <= 10 && g_talk_a_who == w) {
        g_talk_a = 0;
        LOG("[twewy] field: A talks (%s)\n", who);
        c->x[0] = 1;
        return;
    }
    Cpu saved = *c;
    c->x[0] = *(uint64_t *)(uintptr_t)(obj + sprite_off), c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0x6f24cc);  // SpriteEx2.get_Button
    c->x[1] = 0;
    guest_call(c, MAIN_BASE + 0x6ed5b8);  // (its touch check)
    uint64_t r = c->x[0] & 1;
    *c = saved;
    c->x[0] = r;
}
TWEWY_HOOK void twewy_talk_touch_player(Cpu *c) { talk_touch(c, 0x4c, 0x28, "Neku"); }
TWEWY_HOOK void twewy_talk_touch_partner(Cpu *c) { talk_touch(c, 0x70, 0x20, "partner"); }

// The field's talk icons (FieldTalkIcon.IsTouchDown, tools/patches.py replace_fn - asked only by FieldHuman.S_isTouch): the
// people and things to talk to / examine that are no NPC collider - the event marks ("!!" on Hachiko's statue, Day 2)
// among them - which the game takes by a touch on the icon. Each asked (its icon: mTalkIconList @0x18 [id], a TalkIcon:
// mPos @0x18, mAnm @0x24) is recorded; A in the field picks the one nearest Neku (TalkIcon.IsTouchDown answers yes
// for it, once) before his or the partner's own bubble - Y talks to those instead.
#define MAX_TICONS 16
typedef struct { int id, anm; float x, y; uint64_t frame; } TalkIconSeen;
static TalkIconSeen g_ticon[MAX_TICONS];
static int g_ticon_a_id = -1;
static uint64_t g_ticon_a;
TWEWY_HOOK void twewy_talkicon_touch(Cpu *c) {
    uint64_t obj = c->x[0], f = renderer_present_count();
    int id = (int)(int32_t)c->x[1];
    uint64_t list = obj >= GUEST_LO && obj < GUEST_HI ? *(uint64_t *)(uintptr_t)(obj + 0x18) : 0;
    if (list < GUEST_LO || list >= GUEST_HI || id < 0 || (uint32_t)id >= *(uint32_t *)(uintptr_t)(list + 0x18)) { c->x[0] = 0; return; }
    uint64_t icon = *(uint64_t *)(uintptr_t)(list + 0x20 + 8 * (uint64_t)id);
    if (icon < GUEST_LO || icon >= GUEST_HI) { c->x[0] = 0; return; }
    const float *pos = (const float *)(uintptr_t)(icon + 0x18);
    int anm = *(const int32_t *)(uintptr_t)(icon + 0x24);
    int slot = -1;
    for (int i = 0; i < MAX_TICONS; i++) {
        if (g_ticon[i].frame && g_ticon[i].id == id) { slot = i; break; }
        if (slot < 0 && f - g_ticon[i].frame > 3) slot = i;
    }
    if (slot >= 0) {
        if (getenv("TWEWY_LOG_TICON") && (g_ticon[slot].id != id || f - g_ticon[slot].frame > 3))
            LOG("[twewy] talk icon %d (anim %d) at %.0f,%.0f - Neku's head %.0f,%.0f\n", id, anm, pos[0], pos[1], g_neku_hx, g_neku_hy);
        g_ticon[slot] = (TalkIconSeen){id, anm, pos[0], pos[1], f};
    }
    if (g_ticon_a && f - g_ticon_a <= 10 && id == g_ticon_a_id) {
        g_ticon_a = 0;
        LOG("[twewy] field: A touches talk icon %d (anim %d)\n", id, anm);
        c->x[0] = 1;
        return;
    }
    Cpu saved = *c;
    c->x[0] = icon;
    guest_call(c, MAIN_BASE + 0x39A0F4);  // TalkIcon.IsTouchDown (the game's own touch check)
    uint64_t r = c->x[0] & 1;
    *c = saved;
    c->x[0] = r;
}

// The field's people and things (FieldHuman.S_isTouch, tools/patches.py replace_fn - here in full): an NPC is talked to
// by a touch on its sprite's button (mNpcSprite @0x18), a thing with no sprite (Hachiko's statue) by its talk icon when
// that shows "!!" (anim 5: FieldTalkIcon.IsTouchDown). Asked each frame for the ones one can talk to now; each is
// recorded (mTalkIcon @0x50, mDispPos @0x54) and A talks to the one nearest Neku's head (twewy_filter_buttons).
#define MAX_HUMANS 24
typedef struct { uint64_t obj, frame; float x, y; int icon; } HumanSeen;
static HumanSeen g_human[MAX_HUMANS];
static uint64_t g_human_a, g_human_a_obj;
TWEWY_HOOK void twewy_human_touch(Cpu *c) {
    uint64_t obj = c->x[0], f = renderer_present_count();
    if (obj < GUEST_LO || obj >= GUEST_HI) { c->x[0] = 0; return; }
    const float *dp = (const float *)(uintptr_t)(obj + 0x54);
    int icon = *(int32_t *)(uintptr_t)(obj + 0x50);
    int slot = -1;
    for (int i = 0; i < MAX_HUMANS; i++) {
        if (g_human[i].obj == obj) { slot = i; break; }
        if (slot < 0 && f - g_human[i].frame > 3) slot = i;
    }
    if (slot >= 0) {
        static int lg = -1;
        if (lg < 0) lg = getenv("TWEWY_LOG_TICON") != NULL;
        if (lg && (g_human[slot].obj != obj || f - g_human[slot].frame > 3))
            LOG("[twewy] field: talkable %llx icon %d at %.0f,%.0f (Neku's head %.0f,%.0f)\n", (unsigned long long)obj, icon, dp[0],
                dp[1], g_neku_hx, g_neku_hy);
        g_human[slot] = (HumanSeen){obj, f, dp[0], dp[1], icon};
    }
    if (g_human_a && f - g_human_a <= 10 && obj == g_human_a_obj) {
        g_human_a = 0;
        LOG("[twewy] field: A talks to %llx (icon %d)\n", (unsigned long long)obj, icon);
        c->x[0] = 1;
        return;
    }
    Cpu saved = *c;
    uint64_t spr = *(uint64_t *)(uintptr_t)(obj + 0x18), r = 0;
    c->x[0] = 0, c->x[1] = spr, c->x[2] = 0, c->x[3] = 0;
    guest_call(c, MAIN_BASE + 0xCFE07C);  // UnityEngine.Object.op_Inequality(null, sprite)
    if (c->x[0] & 1) {
        c->x[0] = spr, c->x[1] = 0;
        guest_call(c, MAIN_BASE + 0x6F24CC);  // SpriteEx2.get_Button
        c->x[1] = 0;
        guest_call(c, MAIN_BASE + 0x6ED5B8);  // (its touch check)
        r = c->x[0] & 1;
    } else {
        c->x[0] = 0, c->x[1] = 0;
        guest_call(c, MAIN_BASE + 0x37AA28);  // FieldTalkIcon.get_instance
        uint64_t ti = c->x[0];
        c->x[0] = ti, c->x[1] = (uint64_t)(int64_t)icon, c->x[2] = 0;
        guest_call(c, MAIN_BASE + 0x39A070);  // GetAnm
        if ((int32_t)c->x[0] == 5) {
            c->x[0] = ti, c->x[1] = (uint64_t)(int64_t)icon, c->x[2] = 0;
            guest_call(c, MAIN_BASE + 0x39A0B8);  // IsTouchDown (twewy_talkicon_touch)
            r = c->x[0] & 1;
        }
    }
    *c = saved;
    c->x[0] = r;
}

TWEWY_HOOK void twewy_kw_badge(Cpu *c) {
    uint64_t f = renderer_present_count();
    if (f - g_kwb_frame > 5) LOG("[twewy] keyword menu: the badge to touch (A)\n");
    g_kwb_frame = f;
    Cpu saved = *c;
    guest_call(c, MAIN_BASE + 0x116280);  // EventDecide.IsBadgeTouch (the pointer on it)
    uint64_t r = c->x[0] & 1;
    *c = saved;
    if (!r && g_kwb_a && f - g_kwb_a <= 4) { r = 1; g_kwb_a = 0; LOG("[twewy] keyword menu: A touches the badge\n"); }
    c->x[0] = r;
}
TWEWY_HOOK void twewy_talkend_badge(Cpu *c) {
    uint64_t f = renderer_present_count();
    if (f - g_tb_frame > 5) LOG("[twewy] talk: the pin offered (X imprints a meme, A goes on)\n");
    g_tb_frame = f;
    Cpu saved = *c;
    guest_call(c, MAIN_BASE + 0x116280);  // EventDecide.IsBadgeTouch (the pointer on it)
    uint64_t r = c->x[0] & 1;
    *c = saved;
    if (!r && g_tb_x && f - g_tb_x <= 20) { r = 1; g_tb_x = 0; LOG("[twewy] talk: X touches the pin\n"); }
    c->x[0] = r;
}
static bool kwn0_check(uint64_t o) { return *(const int32_t *)(uintptr_t)(o + 0x30) <= 0; }
TWEWY_HOOK void twewy_keyword_touch(Cpu *c) {
    uint64_t o = c->x[0], f = renderer_present_count();
    int cnt = o >= GUEST_LO && o < GUEST_HI && !(o & 7) ? *(int32_t *)(uintptr_t)(o + 0x30) : 0;
    if (cnt < 1 || cnt > 16) cnt = 1;
    if (f - g_kw_frame > 120) {
        g_kw_sel = 0, g_kw_decide = g_kw_cancel = g_kw_preview = g_kw_auto = 0;
        LOG("[twewy] keyword menu: %d plates (d-pad picks, A takes, B backs)\n", cnt);
    }
    g_kw_frame = f, g_kw_cnt = cnt;
    {   // (debug) its state each change: plates up/down @0x1c/0x20, keyword count @0x30, cnt @0x34, x @0x38, top @0x3c,
        // centre @0x40, old plate @0x44, the keywords (int[] @0x28)
        static int32_t last[8];
        const int32_t *q = (const int32_t *)(uintptr_t)(o + 0x18);
        int32_t now[8] = {q[0], q[1], q[2], q[6], q[7], q[8], q[9], q[10] + q[11] * 0};
        now[7] = *(const int32_t *)(uintptr_t)(o + 0x44);
        if (memcmp(now, last, sizeof now)) {
            memcpy(last, now, sizeof now);
            uint64_t kw = *(const uint64_t *)(uintptr_t)(o + 0x28);
            char ks[96] = "";
            if (kw >= GUEST_LO && kw < GUEST_HI) {
                uint32_t n = *(const uint32_t *)(uintptr_t)(kw + 0x18);
                int o2 = 0;
                for (uint32_t i = 0; i < n && i < 12 && o2 < 88; i++) o2 += snprintf(ks + o2, sizeof ks - o2, " %d", *(const int32_t *)(uintptr_t)(kw + 0x20 + 4 * i));
            }
            LOG("[twewy] keyword menu: state %d up %d down %d kwcnt %d cnt %d x %d top %d old %d | keywords%s\n", now[0], now[1], now[2],
                *(const int32_t *)(uintptr_t)(o + 0x30), now[4], now[5], *(const int32_t *)(uintptr_t)(o + 0x3c), now[7], ks);
        }
    }
    // (no keywords up yet - mKeywordCnt @0x30 = 0: the pin is to be touched first, isTouch's -2; it then lays out the memes
    // known, and a plate is touched: its index. B: -2 again, the pin - what a touch on it does with the memes up)
    int kwn = *(const int32_t *)(uintptr_t)(o + 0x30);
    {   // the memes' plates: EventKeyWordMenu.S_PutMenu, once per menu
        // (the game lays its memes out when the pin is touched - a touch the pad has no way to make in this phase: here it
        // is laid out at once, the plates shown with the pin. TWEWY_KW_NOPUT=1: not)
        static int put = -1;
        if (put < 0) put = getenv("TWEWY_KW_NOPUT") == NULL;
        static uint64_t put_done;
        if (put && kwn0_check(o) && f - put_done > 120) {
            put_done = f;
            Cpu sv = *c;
            c->x[0] = o;
            guest_call(c, MAIN_BASE + 0x11ED6C);
            *c = sv;
            LOG("[twewy] keyword menu: S_PutMenu called - kwcnt now %d\n", *(const int32_t *)(uintptr_t)(o + 0x30));
        }
    }
    static int kwtest = -1;
    if (kwtest < 0) kwtest = getenv("TWEWY_KW_TEST") != NULL;
    if (kwtest) kwn = 8;  // (test: the plates' indexes without a list)
    g_kw_cnt = kwn > 0 && kwn <= 16 ? kwn : 1;
    if (g_kw_sel >= g_kw_cnt) g_kw_sel = 0;
    // (the d-pad: a touch on that plate - the game's cursor goes there, mOldPlate @0x44; A: a touch on the plate the
    // cursor is on - it decides - after first moving the cursor there if it isn't)
    int oldp = *(const int32_t *)(uintptr_t)(o + 0x44);
    // (the list up: the cursor on the first - once: a second touch on the plate under the cursor decides)
    if (kwn > 0 && oldp < 0 && !g_kw_auto && !g_kw_preview && !g_kw_decide) g_kw_preview = 1, g_kw_auto = 1;
    if (g_kw_preview && kwn > 0 && oldp == g_kw_sel) g_kw_preview = 0;  // (already there: a touch would decide)
    if (g_kw_preview && kwn > 0) { g_kw_preview = 0; c->x[0] = (uint32_t)g_kw_sel; LOG("[twewy] keyword menu: cursor to %d\n", g_kw_sel); return; }
    // (the game: the first touch on a plate shows its cursor, the next decides - whichever plate: the d-pad's choice is shown
    // by the overlay's box - g_kw_box - and A's touch, after the first one made here, decides it)
    if (g_kw_cancel) { g_kw_cancel = 0; c->x[0] = 0xfffffffeull; LOG("[twewy] keyword menu: B - the pin\n"); return; }
    if (g_kw_decide && kwn <= 0) { g_kw_decide = 0; c->x[0] = 0xfffffffeull; LOG("[twewy] keyword menu: A touches the pin\n"); return; }
    g_kw_plates = kwn > 0 ? kwn : 0, g_kw_top = *(const int32_t *)(uintptr_t)(o + 0x3c);
    g_kw_x = *(const int32_t *)(uintptr_t)(o + 0x38);  // (mX: the speaker's side - the plates go on the other)
    // (A: two touches on the plate, 6 frames apart - the first puts the game's cursor there if it isn't, the second decides;
    // with it there already the first decides and the menu is gone before the second)
    if (g_kw_decide && kwn > 0) {
        if (g_kw_decide == 1 || f - g_kw_decide_t >= 6) {
            g_kw_decide_t = f;
            LOG("[twewy] keyword menu: A touches meme %d of %d (%d)\n", g_kw_sel, kwn, g_kw_decide);
            if (++g_kw_decide > 2) g_kw_decide = 0;
            c->x[0] = (uint32_t)g_kw_sel;
            return;
        }
        c->x[0] = 0xffffffffull;
        return;
    }
    c->x[0] = 0xffffffffull;
}

static bool g_bt_was_live;
TWEWY_HOOK void twewy_set_stick(int32_t lx, int32_t ly, int32_t rx, int32_t ry) { g_stick_lx = lx, g_stick_ly = ly, g_stick_rx = rx, g_stick_ry = ry; }
// The Switch buttons the controller's X, Y, B and A (by their labels), L1 and R1 come in as: TWEWY is never "in play"
// for runtime/hle/input.c (game_in_play: no player hook), so with Face buttons: Labels the four face buttons arrive by
// their labels (bind_face_label) - X as the Switch X, A as A; other settings: their bindings (the Switch button bound to
// the host button that wears the label).
static void pin_buttons(uint64_t bits[6]) {
    extern bool game_in_play(void);
    static const int lab[4] = {BIND_X, BIND_Y, BIND_B, BIND_A};
    bool labels = g_settings.face_buttons == FACE_LABELS && !game_in_play();
    for (int k = 0; k < 4; k++) {
        int bit = lab[k];
        if (!labels) {
            int host = bind_label_host(lab[k]);
            for (int i = 0; i < BIND_PAD_COUNT && i < 16; i++)
                if (g_bind_pad[i] == host) { bit = i; break; }
        }
        bits[k] = BIT(bit);
    }
    bits[4] = BIT(BIND_L), bits[5] = BIT(BIND_R);
    static uint64_t last;
    uint64_t sig = 1;
    for (int k = 0; k < 4; k++) sig = sig * 64 + (uint64_t)__builtin_ctzll(bits[k]);
    if (sig != last) {
        last = sig;
        g_pin_x_bit = bits[0];  // (F2, 2026-12-06: the game's set-switch "X" - the X-labeled button's bit, this mapping)
        LOG("[twewy] pin buttons (%s): X=bit%d Y=bit%d B=bit%d A=bit%d L1=bit%d R1=bit%d -> pins 1-6, left to right\n",
            labels ? "by label" : "by binding", __builtin_ctzll(bits[0]), __builtin_ctzll(bits[1]), __builtin_ctzll(bits[2]),
            __builtin_ctzll(bits[3]), BIND_L, BIND_R);
    }
}
TWEWY_HOOK void twewy_pin_gate(Cpu *c) {  // (BattleBadge.IsBoot, after IsValidBadge: x19 = the badge, w0 = valid)
    if (g_partner_pin && c->x[19] == g_deck[PARTNER_K].badge) {  // (hers: is she free?)
        g_partner_poll = renderer_present_count();
        if (c->x[0] & 1) g_partner_ok = g_partner_poll;
    } else g_boot_poll = renderer_present_count();  // (the game is asking the pins: Neku can take one now)
    static int off = -1;
    if (off < 0) { const char *e = getenv("TWEWY_PIN_GATE"); off = e && *e == '0'; }
    {   // (debug) TWEWY_LOG_VALID: the pressed pin's IsValidBadge each frame while its gesture runs / the command it sees
        static int lv = -1;
        if (lv < 0) lv = getenv("TWEWY_LOG_VALID") != NULL;
        if (lv && g_pr.on && c->x[19] == g_pr.badge && renderer_present_count() - g_pr.at < 60)
            LOG("[twewy] valid: pin %d valid %d command %d trigger %s (frame %llu)\n", g_pr.k, (int)(c->x[0] & 1), g_bt.cmd,
                g_bt.trig_player ? "NEKU" : "-", (unsigned long long)renderer_present_count());
    }
    if (off || !g_gate_on || !(c->x[0] & 1)) return;
    uint64_t bd = c->x[19];
    bool in_time = renderer_present_count() <= g_gate_until || g_hold || g_gest_n;
    if (bd == g_gate_badge && in_time) return;
    int k = -1;
    for (int i = 0; i < g_ndeck; i++)
        if (g_deck[i].badge == bd) { k = i; break; }
    if (k < 0 && g_partner_pin && g_deck[PARTNER_K].badge == bd) k = PARTNER_K;
    if (k < 0) {  // (not a deck pin: the partner's when it isn't in the list, the special..) - the partner's is gated too
        uint64_t bm = *(uint64_t *)(uintptr_t)(bd + 0x20);  // (BattleBadge.BattleManagerObject)
        if (!(bm >= GUEST_LO && bm < GUEST_HI && *(uint64_t *)(uintptr_t)(bm + 0x118) == bd)) return;
        if (g_gate_badge == GATE_PARTNER && in_time) return;  // (ZL's tap on the partner's icon)
    } else {
        if (k == PARTNER_K && g_gate_badge == GATE_PARTNER && in_time) return;
        int psych = g_deck[k].psych;
        if (k != PARTNER_K && (psych < 0 || psych >= 80 || g_psych_gesture[psych] == G_NONE)) return;  // (automatic pins)
    }
    c->x[0] = 0;
    // (IsBoot asks every pin every frame, gesture or not: logged once a pin per gesture window, debug only)
    static int log = -1;
    if (log < 0) log = getenv("TWEWY_LOG_GATE") != NULL;
    static uint64_t last_f[MAX_DECK + 2];
    uint64_t f = renderer_present_count();
    int slot = k < 0 ? MAX_DECK + 1 : k;
    if (log && in_time && f - last_f[slot] > 60) {
        LOG("[twewy] pin gate: %s %d held back while pin %s's gesture runs (frame %llu)\n", k == PARTNER_K || k < 0 ? "partner pin" : "pin",
            k, g_gate_badge == GATE_PARTNER ? "partner" : "another", (unsigned long long)f);
        last_f[slot] = f;
    }
}
static bool g_gest_again;  // (pin_gesture called by twewy_pin_gesture_again: the retry count stays)
// The way a slash pin wants its slash, by its psychic's class (BattleBadge @0x30 -> klass name): the boot checks that
// test BattleTouch.SlashVector - PiercingPillarSlash (Ice Risers, ICEPILLAR_S) y <= 0; PsychicUtility.IsSlashDir 0 UP
// (|x| < |y|, y < 0: VolcanicUpper/Fire), 1 DOWN (GraveMarker, SwordFallFire), 2 SIDEWAYS (|x| > |y|: StrikeSpear).
// The perpendicular-to-Neku slash went every way: 5 of 29 Ice Risers presses fired (deck slot 2, 2026-12-04).
enum { SD_ANY, SD_UP, SD_UPISH, SD_DOWN, SD_SIDE };
static const char *badge_class(uint64_t badge) {
    uint64_t ps = *(uint64_t *)(uintptr_t)(badge + 0x30);
    if (ps < GUEST_LO || ps >= GUEST_HI) return "";
    uint64_t kl = *(uint64_t *)(uintptr_t)ps;
    if (kl < GUEST_LO || kl >= GUEST_HI) return "";
    uint64_t nm = *(uint64_t *)(uintptr_t)(kl + 0x10);
    return nm >= GUEST_LO && nm < GUEST_HI ? (const char *)(uintptr_t)nm : "";
}
static int slash_dir(uint64_t badge) {
    const char *c = badge_class(badge);
    if (!strcmp(c, "PiercingPillarSlash")) return SD_UPISH;
    if (!strcmp(c, "VolcanicUpper") || !strcmp(c, "VolcanicUpperFire")) return SD_UP;
    if (!strcmp(c, "GraveMarker") || !strcmp(c, "SwordFallFire")) return SD_DOWN;
    if (!strcmp(c, "StrikeSpear")) return SD_SIDE;
    return SD_ANY;
}
// The gesture a pin's psychic boots on, by its CLASS where the game's own check says it plainly (each class's
// GetIsBootPsychic, read 2026-12-04, every pin checked): the psych table above went by
// the names' letters, and some were wrong - SparkPoint (THUNDERBALL_Z) wants a DRAG (TouchCommand 6) not begun on Neku,
// not a circle (0 of 9 fired); FlamePoint / EnergeShot / PatrolShotS / FireShot / StrikeSpear / LaserNovaS boot on
// BattleTouch.GetSlashObject(PLAYER) - a slash ACROSS NEKU, the shot going the slash's way (0 of 29 EnergeShot slashes
// at the foe fired). -1: the table's.
static int class_gesture(uint64_t badge) {
    const char *c = badge_class(badge);
    static const char *const neku[] = {"FlamePoint", "EnergeShot", "PatrolShotS", "FireShot", "StrikeSpear", "LaserNovaS"};
    // (Freeze, PsychokinesisD: a DRAG that began ON the foe and is still on it - TouchTriggerObject == TouchCurrentObject, an
    // enemy that can be caught: ICEBIND_P was a press at it, 1 of 7 as a drag beside it. Freeze keeps it (a foe caught in
    // place); PsychokinesisD's is rerouted to G_PK_THROW in pin_gesture when the pin aims at an obstacle - a grab-and-throw,
    // a different chain (Catch -> Stay -> Move -> Clip), BUG-005.)
    if (!strcmp(c, "Freeze") || !strcmp(c, "PsychokinesisD")) return G_DRAG_ON;
    if (!strcmp(c, "PsychokinesisT")) return G_TAP;
    if (!strcmp(c, "PsychokinesisS")) return G_SLASH;
    static const char *const drag[] = {"SparkPoint", "Pyrokinesis", "PyrokinesisTwister", "PressurizeMine",
                                       "SkeweredSword", "ThunderStorm", "ApportCircle", "VortexSaberCircle"};
    if (!strcmp(c, "Teleport")) return G_TAP_GROUND;
    static const char *const tap[] = {"ApportTouch", "LightningArrestor", "LimeSummoning", "PatrolShotT", "SplashPoint",
                                      "ThunderBolt", "ThunderPoint", "TimeBomb"};
    static const char *const rep_[] = {"DischargeRepeat", "PiercingPillarRepeat", "StardustRapier"};
    static const char *const rub[] = {"DischargeRub", "EarthShake", "SonicBoom", "StreetLive", "Twister", "VortexSaberMike"};
    static const char *const slash[] = {"Entanglement", "LightningVolt", "PiercingPillarSlash"};
#define IN(a) for (size_t i = 0; i < sizeof a / sizeof *a; i++) if (!strcmp(c, a[i]))
    IN(neku) return G_SLASH_NEKU;
    IN(drag) return G_DRAG;
    IN(tap) return G_TAP;
    IN(rep_) return G_REPEAT;
    IN(rub) return G_RUB;
    IN(slash) return G_SLASH;
#undef IN
    return -1;
}
// The pin's trigger (BadgeData.PsychicsTrigger @0x38) names the gesture outright - found across all 68 attack types,
// 2026-12-04: 1 a touch on the pin, 2 a slash across Neku, 3 a press on Neku, 4 a drag from Neku; 6-11 at a foe: slash,
// tap, repeated taps, rub, drag on it, press; 12-15 at an obstacle (Psychokinesis: slash, tap, press, drag); 19-24
// anywhere: slash, tap, repeated taps, rub, press, drag. -1: unknown.
static int trigger_gesture(int t) {
    switch (t) {
    case 1: return G_ICON;
    case 2: return G_SLASH_NEKU;
    case 3: return G_PUSH_NEKU;
    case 4: return G_DASH;
    case 6: case 12: case 19: return G_SLASH;
    case 7: case 13: case 20: return G_TAP;
    case 8: case 21: return G_REPEAT;
    case 9: case 22: return G_RUB;
    case 10: case 15: return G_DRAG_ON;
    case 11: case 14: case 23: return G_PUSH;
    case 24: return G_DRAG;
    }
    return -1;
}
static int pin_gesture_of(const DeckPin *d) {
    {   // (the class's own rule where it is more particular than the trigger: Teleport's open ground, Freeze's catch..)
        const char *c = badge_class(d->badge);
        if (!strcmp(c, "Teleport")) return G_TAP_GROUND;
        // (the barriers - PsychicsBarrier.CheckBarrierBoot: a DRAG whose object is Neku while he is NOT set walking
        // (GetIsBootMove): the finger held on where he stands. NegativeBarrier's trigger says drag-from-Neku)
        if (strstr(c, "Barrier")) return G_PUSH_NEKU;
    }
    int g = trigger_gesture(d->trigger);
    if (g < 0) g = class_gesture(d->badge);
    return g >= 0 ? g : d->psych >= 0 && d->psych < 80 ? g_psych_gesture[d->psych] : G_NONE;
}
static void pin_press_begin(int k);
// (2026-12-06, L2) TWEWY_LOG_ENEMIES: the foes @ press - the harness's per-press snapshot (S3/S4 pick the intended
// foe from it): every foe in the game's EnemyList with the enemy log's own numbers - list index, class, screen spot,
// hp - one space-separated list, made at pin_gesture time.
static void foes_at_press(void) {
    static int le = -1;
    if (le < 0) le = getenv("TWEWY_LOG_ENEMIES") != NULL;
    if (!le) return;
#define GP(p) ((p) >= GUEST_LO && (p) < GUEST_HI && !((p) & 7))
    char buf[1024];
    int len = 0, n = 0;
    if (GP(g_view_bm)) {
        uint64_t el = *(uint64_t *)(uintptr_t)(g_view_bm + 0x130);  // EnemyList (ArrayList: _size @0x10, _items @0x18)
        if (GP(el)) {  // (BUG-080: the list can be absent - a battle's first live frames or a teardown window; every other reader of this field guards it, battle_positions:1375)
            int32_t cnt = *(int32_t *)(uintptr_t)(el + 0x10);
            uint64_t items = *(uint64_t *)(uintptr_t)(el + 0x18);
            for (int k = 0; k < cnt && k < 64 && GP(items); k++) {
                uint64_t e = *(uint64_t *)(uintptr_t)(items + 0x20 + 8 * k);
                if (!GP(e)) continue;
                uint64_t kl = *(uint64_t *)(uintptr_t)e;  // (the class name, the way the enemy log reads it)
                uint64_t nm = GP(kl) ? *(uint64_t *)(uintptr_t)(kl + 0x10) : 0;
                const float *ep = (const float *)(uintptr_t)(e + 0xd4);
                int w = snprintf(buf + len, sizeof buf - (size_t)len, "%s%d:%s@%.0f,%.0f hp %d/%d", len ? "; " : "", k,
                    nm >= GUEST_LO && nm < GUEST_HI ? (const char *)(uintptr_t)nm : "?",
                    (ep[0] - g_view_rc[0]) * g_view_k[0], (ep[1] - g_view_rc[1]) * g_view_k[1],
                    *(int32_t *)(uintptr_t)(e + 0x88), *(int32_t *)(uintptr_t)(e + 0x8c));
                if (w < 0 || (size_t)len + (size_t)w >= sizeof buf) break;  // (a full buffer: the snapshot stops there)
                len += w, n++;
            }
        }
    }
#undef GP
    LOG("[twewy] battle: foes @ press: %s\n", n ? buf : "none");
}
static void pin_gesture(int k, uint64_t bit) {
    const DeckPin *d = &g_deck[k];
    if (!g_gest_again) g_gest_retry = 0, pin_press_begin(k);
    g_press_k = k, g_press_bit = bit, g_pr.bit = bit;  // (F7, 2026-12-06: the re-press uses this press's own bit)
    g_press_partner = k == PARTNER_K;
    foes_at_press();
    gate_pin(d->badge, 45);
    // (the Psychokinesis pins move the battlefield's obstacles - their touch is on one, 0 of 65 at the foe, 2026-12-04)
    g_aim_obs = k != PARTNER_K && (!strncmp(badge_class(d->badge), "Psychokinesis", 13) || (d->trigger >= 12 && d->trigger <= 15));
    // (Freeze / RockBind take only a foe that can be caught - PsychicUtility.IsCatchObject: bosses and big Noise can't;
    // the nearest foe was often one of those, 1 of 4 Freezes fired)
    g_aim_catch = k != PARTNER_K && (!strcmp(badge_class(d->badge), "Freeze") || !strcmp(badge_class(d->badge), "RockBind"));
    if (g_aim_catch && !g_bt.ctarget) LOG("[twewy] battle: pin %d (%s) - no foe it can catch on screen\n", k, badge_class(d->badge));
    if (g_aim_obs && !g_bt.obs) LOG("[twewy] battle: pin %d (%s) - no obstacle on screen to move\n", k, badge_class(d->badge));
    int g = k == PARTNER_K ? (d->psych >= 0 && d->psych < 80 ? g_psych_gesture[d->psych] : G_NONE) : pin_gesture_of(d);
    if (k == PARTNER_K && g == G_NONE) g = G_TAP;  // (a partner's pin: its attack is a tap at the foe)
    if (g == G_DRAG_ON && g_aim_obs) g = G_PK_THROW;  // (an obstacle drag - PsychokinesisD, the trigger 12-15 pins: a
    // grab-and-throw, HOLD_PK's wiggle-drag-hold chain (BUG-005); Freeze's foe drag keeps G_DRAG_ON - g_aim_obs is false)
    {   // (test only) TWEWY_TEST_GESTURE=<pin>:<gesture number>[,...]: those pins' gestures made as others (0:10 = dash)
        const char *e = getenv("TWEWY_TEST_GESTURE");
        for (; e && *e; e = strchr(e, ',') ? strchr(e, ',') + 1 : NULL)
            if (atoi(e) == k && strchr(e, ':')) { g = atoi(strchr(e, ':') + 1); break; }
    }
    float tx, ty, nx = g_bt.nx, ny = g_bt.ny - 40;
    bool stroke = g == G_SLASH || g == G_SLASH_DOWN || g == G_DRAG || g == G_SHAKE || g == G_CIRCLE;
    aim_point(&tx, &ty, !stroke);  // (on the foe; a tap's off Neku)
    if (k == PARTNER_K && g_bt.ptarget)  // (hers: one she can hit)
        aim_from(g_bt.px, g_bt.py - 40, g_bt.pbox ? g_bt.pb : NULL, &tx, &ty, !stroke);
    if (k != PARTNER_K && !strcmp(badge_class(d->badge), "LimeSummoning")) {  // (the Rhyme pin: Rhyme lands where the tap
        // is - on Konishi's glowing spot (battle_positions), kept off Neku within 90 px of it if he stands on it)
        if (g_bt.rhyme) {
            float sb[4] = {g_bt.rx - 90, g_bt.ry - 70, g_bt.rx + 90, g_bt.ry + 70};
            aim_from(g_bt.rx, g_bt.ry, sb, &tx, &ty, true);
            if (!g_gest_again) LOG("[twewy] battle: Rhyme pin - at Konishi's glowing spot %.0f,%.0f (tap %.0f,%.0f; Neku %.0f,%.0f)\n",
                                   g_bt.rx, g_bt.ry, tx, ty, g_bt.nx, g_bt.ny);
        } else if (!g_gest_again) LOG("[twewy] battle: Rhyme pin - Konishi's spot not found: at the target\n");
    }
    g_gest_avoid = g != G_DASH && g != G_SLASH_NEKU && g != G_ICON && g != G_NONE && g != G_PUSH_NEKU && g != G_REPEAT_NEKU;
    float vx = tx - nx, vy = ty - ny, l = sqrtf(vx * vx + vy * vy);
    if (l < 1) vx = 1, vy = 0, l = 1;
    vx /= l, vy /= l;
    for (int r = 0; r < g_gest_retry; r++) { float t = vx; vx = -vy, vy = t; }  // (each retry: a quarter turn)
    if (g == G_TAP || g == G_SLASH || g == G_CIRCLE || g == G_ICON || g == G_SLASH_NEKU || g == G_SLASH_DOWN) g_pin_repeat = k, g_pin_repeat_bit = bit, g_pin_repeat_held = true;
    else g_pin_repeat = -1;
    switch (g) {
    case G_TAP: {
        GPoint p[2] = {{tx, ty, 3}, {tx, ty, 1}};
        gesture("pin: tap", 2, p);
        if (getenv("TWEWY_LOG_SLASH"))
            LOG("[twewy] battle: tap target %.0f,%.0f box %.0f..%.0f x %.0f..%.0f (%s), Neku box %.0f..%.0f x %.0f..%.0f\n",
                k == PARTNER_K ? g_bt.px : g_bt.tx, k == PARTNER_K ? g_bt.py : g_bt.ty, k == PARTNER_K ? g_bt.pb[0] : g_bt.tb[0],
                k == PARTNER_K ? g_bt.pb[2] : g_bt.tb[2], k == PARTNER_K ? g_bt.pb[1] : g_bt.tb[1], k == PARTNER_K ? g_bt.pb[3] : g_bt.tb[3],
                k == PARTNER_K ? "partner's" : "Neku's", g_bt.nb[0], g_bt.nb[2], g_bt.nb[1], g_bt.nb[3]);
        break;
    }
    case G_SLASH: {  // (across the target, quickly - from a side that is off Neku)
        float ux = -vy, uy = vx, sk;
        int sd = slash_dir(d->badge);
        if (sd == SD_UP || sd == SD_UPISH) ux = 0, uy = -1, sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, sd == SD_UP ? 30 : 75);
        else if (sd == SD_DOWN) ux = 0, uy = 1, sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, 30);
        else if (sd == SD_SIDE) {  // (from the side away from Neku)
            ux = tx >= g_bt.nx ? 1 : -1, uy = 0;
            sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, 30);
            if (in_neku(tx - ux * 110 * sk, ty - uy * 110 * sk, neku_margin())) ux = -ux, uy = 0, sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, 30);
        } else sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, 180);
        if (sd != SD_ANY && !g_gest_again) LOG("[twewy] battle: pin %d (%s) wants its slash %s\n", k, badge_class(d->badge),
                                               sd == SD_DOWN ? "down" : sd == SD_SIDE ? "sideways" : "up");
        // (as long past the foe as before it: the shot / fire slashes - FlamePoint, StraightShot.. - boot on
        // BattleTouch.GetSlashObject, which tests the slash's MIDDLE against the foe's box; a stroke lengthened only at its
        // start had its middle off the foe and nothing fired - Fireball 5 of 9 under quick presses, 2026-12-04)
        float px = ux * 110 * sk, py = uy * 110 * sk;
        GPoint p[3] = {{tx - px, ty - py, 3}, {tx + px, ty + py, 1}, {tx + px, ty + py, 1}};
        gesture("pin: slash", 3, p);
        break;
    }
    case G_DRAG:  // (through the target from beside it and back, for as long as the button is held: a drag pin's fire
                  // keeps coming while the finger moves - at least one pass)
        hold_start(HOLD_SWEEP, "pin: drag (held: sweeps)");
        g_hold_bit = bit;
        break;
    case G_CIRCLE: {  // (round the target, twice - ApportCircle / VortexSaberCircle take a DRAG, command 6: ~18 px a
                      // frame)
        // (17 points 0.8 rad apart: two real turns - six 2.5 rad chords drew a star - 4 frames a chord, ~15 px a frame)
        GPoint p[17];
        float a0 = 0;  // (begun at a point of the ring off Neku)
        for (int i = 0; i < 16; i++, a0 += 0.4f)
            if (!in_neku(tx + cosf(a0) * 90, ty + sinf(a0) * 70, neku_margin()) && on_screen(tx + cosf(a0) * 90, ty + sinf(a0) * 70)) break;
        for (int i = 0; i < 17; i++) {
            float a = a0 + i * 0.8f;  // (two turns)
            p[i] = (GPoint){tx + cosf(a) * 90, ty + sinf(a) * 70, i < 16 ? 4 : 1};
        }
        gesture("pin: circle", 17, p);
        break;
    }
    case G_SLASH_NEKU: {  // (across Neku, toward the target: through the middle of his body - the game tests the slash's
        // middle against his slash box (Thick 15, Height 120: about 40 x 160 touch px) - begun outside his touch box, so
        // the touch is no touch on him; as long past him as before. StrikeSpear's must be sideways (IsSlashDir 2))
        float cx = g_bt.nx, cy = g_bt.ny - 80;
        float ux = tx - cx, uy = ty - cy, ul = sqrtf(ux * ux + uy * uy);
        if (ul < 1) ux = 1, uy = 0, ul = 1;
        ux /= ul, uy /= ul;
        if (!strcmp(badge_class(d->badge), "StrikeSpear")) ux = tx >= cx ? 1 : -1, uy = 0;
        float r = 130;
        for (int t = 0; t < 30; t++, r += 10)
            if (!in_neku(cx - ux * r, cy - uy * r, 14) && on_screen(cx - ux * r, cy - uy * r)) break;
        GPoint p[3] = {{cx - ux * r, cy - uy * r, 3}, {cx + ux * r, cy + uy * r, 1}, {cx + ux * r, cy + uy * r, 1}};
        gesture("pin: slash across Neku", 3, p);
        break;
    }
    case G_SLASH_DOWN: {  // (down through the target - within 35 degrees of straight down, off Neku)
        float ux = 0, uy = 1;
        float sk = safe_stroke(tx, ty, &ux, &uy, 110, 110, 30);
        GPoint p[3] = {{tx - ux * 110 * sk, ty - uy * 110 * sk, 3}, {tx + ux * 110 * sk, ty + uy * 110 * sk, 1}, {tx + ux * 110 * sk, ty + uy * 110 * sk, 1}};
        gesture("pin: slash down", 3, p);
        break;
    }
    case G_PUSH: hold_start(HOLD_PUSH, "pin: press"); g_hold_x = tx, g_hold_y = ty; g_hold_bit = bit; break;
    case G_REPEAT: hold_start(HOLD_REPEAT, "pin: repeated taps"); g_hold_bit = bit; break;
    case G_RUB: hold_start(HOLD_RUB, "pin: rub"); g_hold_bit = bit; break;
    case G_DRAG_ON: hold_start(HOLD_DRAGON, "pin: drag on the foe"); g_hold_bit = bit; break;
    case G_PK_THROW: {  // (grab-and-throw, HOLD_PK: the drag begins on the obstacle (tx,ty: aim_point's, g_aim_obs) and is
        // dragged to the foe's aim, then held there to charge the toss; no foe on screen: a grab-and-hold on the obstacle)
        float ex = tx, ey = ty;
        if (g_bt.target) aim_from(target_x(), target_y(), g_bt.tbox ? g_bt.tb : NULL, &ex, &ey, true);
        if (g_bt.target) {
            float dx = ex - tx, dy = ey - ty, dl = sqrtf(dx * dx + dy * dy);
            LOG("[twewy] battle: pk grab-throw: drag %.0f,%.0f -> %.0f,%.0f (%.0f px, %d frames at <=14 px a frame), then hold to throw\n",
                tx, ty, ex, ey, dl, (int)fmaxf(16, ceilf(dl / 14)));
        } else
            LOG("[twewy] battle: pin %d (%s) - no foe on screen: pk grab and hold on the obstacle\n", k, badge_class(d->badge));
        hold_start(HOLD_PK, "pin: pk grab and throw"); g_hold_bit = bit;
        break;
    }
    case G_TAP_GROUND: {  // (on open ground beside the target - no foe, no obstacle, not Neku: Teleport's tap wants nothing
        // under it, TouchTriggerObject none; 0 of 19 taps on the foe fired)
        float gx = tx, gy = ty;
        for (int ring = 0; ring < 3; ring++)
            for (int a8 = 0; a8 < 8; a8++) {
                float an = a8 * 0.785f + ring * 0.39f, rr = 130 + 60 * ring;
                float x = tx + cosf(an) * rr, y = ty + sinf(an) * rr * 0.7f;
                bool bad = !on_screen(x, y) || in_neku(x, y, 20);
                for (int i = 0; i < g_bt.nfb && !bad; i++)
                    bad = x > g_bt.fb[i][0] - 20 && x < g_bt.fb[i][2] + 20 && y > g_bt.fb[i][1] - 20 && y < g_bt.fb[i][3] + 56;
                if (!bad && g_bt.obs) bad = x > g_bt.obx[0] - 20 && x < g_bt.obx[2] + 20 && y > g_bt.obx[1] - 20 && y < g_bt.obx[3] + 56;
                if (!bad) { gx = x, gy = y; goto found; }
            }
    found:;
        GPoint p[2] = {{gx, gy, 3}, {gx, gy, 1}};
        gesture("pin: tap on open ground", 2, p);
        break;
    }
    case G_PUSH_NEKU:  // (a spot on him, kept where it began: followed, the finger moved as he did - a drag, never a press)
        hold_start(HOLD_NEKU, "pin: press on Neku"); g_hold_bit = bit; g_hold_x = g_bt.nx, g_hold_y = g_bt.ny; break;  // (exactly where he stands: off it by 30 px he walked to the finger - a drag)
    case G_REPEAT_NEKU: hold_start(HOLD_REPEAT_NEKU, "pin: taps on Neku"); g_hold_bit = bit; break;
    case G_SHAKE: hold_start(HOLD_SHAKE, "pin: shake (big strokes)"); g_hold_bit = bit; break;
    case G_DASH: {  // (from Neku, 400 touch px toward the target in 18 frames - past 320 the game boots it - then let go)
        float sx = g_bt.nx, sy = g_bt.ny;
        float dvx = tx - sx, dvy = ty - sy, dl = sqrtf(dvx * dvx + dvy * dvy);
        if (dl < 1) dvx = 1, dvy = 0, dl = 1;
        dvx /= dl, dvy /= dl;
        // (a steady 20 px a frame: faster and the game reads the end as a slash, command 4, before it is 320 px out)
        GPoint p[4] = {{sx, sy, 2}, {sx + dvx * 40, sy + dvy * 40, 18}, {sx + dvx * 400, sy + dvy * 400, 4}, {sx + dvx * 400, sy + dvy * 400, 1}};
        gesture("pin: dash (from Neku)", 4, p);
        break;
    }
    case G_ICON: {  // (a touch on the pin itself: BattleBadge.BadgePosition @0x80, UI world as the buttons')
        const float *bp = (const float *)(uintptr_t)(d->badge + 0x80);
        float ix = 640 + bp[0] * 0.75f, iy = 360 - bp[1] * 0.75f;
        LOG("[twewy] battle: pin %d's icon at %.0f,%.0f (UI %.1f,%.1f) - Neku hp %d/%d\n", k, ix, iy, bp[0], bp[1], g_bt.hp, g_bt.hpmax);
        GPoint p[2] = {{ix, iy, 3}, {ix, iy, 1}};
        gesture("pin: touch the pin", 2, p);
        break;
    }
    default:
        if (d->psych < 0 || d->psych >= 80) LOG("[twewy] battle: pin %d has no attack to use (psych %d: a passive pin)\n", k, d->psych);
        else if (g == G_NONE) LOG("[twewy] battle: pin %d (%s) works by itself - no gesture to make\n", k, badge_class(d->badge));
        else LOG("[twewy] battle: pin %d's gesture (%s) isn't made by the pad yet\n", k, g_gname[g]);
        break;
    }
}
void twewy_pin_gesture_again(void) {
    if (g_press_k < 0) return;
    g_gest_again = true;
    pin_gesture(g_press_k, g_press_bit);
    g_gest_again = false;
}
// Each press's result, logged once its gesture is over (+20 frames): did the pin fire (its gauge / uses moved or its
// state changed), where the game said the touch began, the touch commands it made of it (2026-12-03: a player's dead
// presses - checkable in their own sessions' logs).
static void pin_press_result(void);
// the last press done with: it fired, or its gesture ended 10 frames ago without (its own retries, pin_press_watch, are
// gestures too), or it has had 1.5 s - the next press in line waits for that, so it doesn't cut the last one short
static bool pr_settled(void) {
    if (!g_pr.on || g_pr.k < 0) return true;
    uint64_t f = renderer_present_count();
    if (f - g_pr.first_at >= 150) return true;  // (2.5 s: a drag pin's retry is a 56-frame sweep)
    float u = *(float *)(uintptr_t)(g_pr.badge + 0xD4);
    int st = g_pr.k == PARTNER_K ? g_deck[PARTNER_K].status : g_pr.k < g_ndeck ? g_deck[g_pr.k].status : -1;
    if (fabsf(u - g_pr.use) >= 0.5f || (st >= 0 && st != g_pr.status) || g_pr.status != 3) return true;
    if (g_pr.k == PARTNER_K) return true;  // (her gauge moves only when she attacks, later)
    return g_pr.done && f - g_pr.done >= 10;
}
static void pin_press_begin(int k) {
    if (g_auto_again && g_pr.on && g_pr.k == k) { g_pr.done = 0, g_pr.at = renderer_present_count(); return; }
    if (g_pr.on) pin_press_result();
    g_pr.first_at = renderer_present_count(), g_pr.again_n = 0;
    const DeckPin *d = &g_deck[k];
    g_pr.k = k, g_pr.badge = d->badge, g_pr.use = *(float *)(uintptr_t)(d->badge + 0xD4), g_pr.status = d->status;
    g_pr.at = renderer_present_count(), g_pr.done = 0, g_pr.cmds = 0, g_pr.began = -1, g_pr.on = true, g_pr.busy[0] = 0;
}
static void pin_press_watch(void) {
    if (!g_pr.on) return;
    uint64_t f = renderer_present_count();
    if (g_bt.cmd > 0 && g_bt.cmd < 32) g_pr.cmds |= 1u << g_bt.cmd;
    if (g_finger_down && g_pr.began < 0 && f - g_pr.at >= 3) g_pr.began = g_bt.trig_player;
    if (g_bt.held_psych && !g_pr.busy[0] && g_bt.cmd >= 2) {  // (what Neku was doing as the gesture landed)
        uint64_t kl = *(uint64_t *)(uintptr_t)g_bt.held_psych;
        uint64_t nm = kl >= GUEST_LO && kl < GUEST_HI ? *(uint64_t *)(uintptr_t)(kl + 0x10) : 0;
        snprintf(g_pr.busy, sizeof g_pr.busy, "%s", nm >= GUEST_LO && nm < GUEST_HI ? (const char *)(uintptr_t)nm : "?");
    }
    bool running = g_gest_n > 0 || g_hold != 0;
    if (running) { g_pr.done = 0; return; }
    if (!g_pr.done) g_pr.done = f;
    // A ready pin that didn't take its press - its last use still running (PsychicsBase.GetIsBusyTask: a ShockWave's
    // wave in flight), Neku in the air (IsCheckLandOnly), the touch landing a frame early - is pressed again, as a
    // player would, up to 4 times in 1.5 s: never a held button (that repeats by itself), never the partner (her
    // gauge moves only when she attacks, later), only at a foe and when Neku can take a pin (2026-12-04).
    if (f - g_pr.done == 8 && g_pr.status == 3 && g_pr.k >= 0 && g_pr.k < g_ndeck && g_deck[g_pr.k].badge == g_pr.badge &&
        g_pr.again_n < 4 && f - g_pr.first_at < 150 && g_bt.target && g_pin_pending < 0 &&
        !(g_bt.hp >= g_bt.hpmax && !strcmp(badge_class(g_pr.badge), "PsychicsRecovery")) &&
        !(g_pin_repeat == g_pr.k && g_pin_repeat_held)) {
        float u = *(float *)(uintptr_t)(g_pr.badge + 0xD4);
        if (fabsf(u - g_pr.use) < 0.5f && g_deck[g_pr.k].status == g_pr.status) {
            if (!pins_accepting()) { g_pr.done = f - 7; return; }  // (once Neku can take one)
            g_pr.again_n++;
            LOG("[twewy] battle: pin %d didn't take the press - again (%d)\n", g_pr.k, g_pr.again_n);
            g_auto_again = true;
            pin_gesture(g_pr.k, g_pr.bit);
            g_auto_again = false;
            return;
        }
    }
    if (f - g_pr.done < 60 && f - g_pr.at < 900) return;
    pin_press_result();
}
static void pin_press_result(void) {
    g_pr.on = false;
    int st = -1;
    float use = g_pr.use;
    for (int i = 0; i < g_ndeck; i++)
        if (g_deck[i].badge == g_pr.badge) st = g_deck[i].status, use = *(float *)(uintptr_t)(g_pr.badge + 0xD4);
    if (g_pr.k == PARTNER_K && g_deck[PARTNER_K].badge == g_pr.badge) st = g_deck[PARTNER_K].status, use = *(float *)(uintptr_t)(g_pr.badge + 0xD4);
    char cm[64] = "";
    for (int c = 1; c < 32; c++)
        if (g_pr.cmds & (1u << c)) snprintf(cm + strlen(cm), sizeof cm - strlen(cm), "%s%d", *cm ? "," : "", c);
    bool fired = fabsf(use - g_pr.use) >= 0.5f || (st != g_pr.status && st >= 0);
    LOG("[twewy] battle: press result: pin %d %s (use %.0f -> %.0f, state %d -> %d) - began on %s, commands %s%s%s%s\n", g_pr.k,
        fired ? "FIRED" : g_pr.status != 3 ? "not ready" :
        g_bt.hp >= g_bt.hpmax && !strcmp(badge_class(g_pr.badge), "PsychicsRecovery") ? "not needed (HP full)" :
        // (Teleport / Invisble: the game refuses them while Neku is slowed - GetIsBootPsychic wants ReviseMove 100)
        g_bt.speed < 100 && (!strcmp(badge_class(g_pr.badge), "Teleport") || !strcmp(badge_class(g_pr.badge), "Invisble")) ?
        "not possible (Neku slowed: the game allows it only at full speed)" : "NOT FIRED",
        g_pr.use, use, g_pr.status, st,
        g_pr.began < 0 ? "?" : g_pr.began ? "NEKU" : "foe/ground", *cm ? cm : "-", g_gest_retry ? " (retried)" : "",
        g_pr.busy[0] ? ", Neku was doing " : "", g_pr.busy);
    if (g_pr.again_n) LOG("[twewy] battle: (that press was made %d more time%s)\n", g_pr.again_n, g_pr.again_n > 1 ? "s" : "");
}
// (2026-12-06, L3) a deck pin's gauge or state moving with no press of its own: the harness's isolation check (S1, S9) -
// the original bug class (a button fired the OTHER slash pin; patches.py:120) would show here, as a press that never
// was. Automatic pins fire on their own (G_NONE - the gate's test, twewy_pin_gate) and a tracked press's own changes
// are expected: both suppressed. Called from battle_deck each frame.
static void deck_untracked_watch(int n) {
    for (int i = 0; i < n; i++) {
        float u = *(float *)(uintptr_t)(g_deck[i].badge + 0xD4);
        int st = g_deck[i].status;
        bool tracked = g_pr.on && g_pr.badge == g_deck[i].badge;
        bool automatic = g_deck[i].psych < 0 || g_deck[i].psych >= 80 || g_psych_gesture[g_deck[i].psych] == G_NONE;
        if (g_pin_seen[i] && !tracked && !automatic && (fabsf(u - g_pin_seen_use[i]) >= 0.5f || st != g_pin_seen_st[i]))
            LOG("[twewy] battle: pin %d's gauge moved with no press (%.0f -> %.0f, state %d -> %d)\n", i, g_pin_seen_use[i], u,
                g_pin_seen_st[i], st);
        g_pin_seen[i] = true, g_pin_seen_use[i] = u, g_pin_seen_st[i] = st;
    }
}
// The talk's choices (EventChoice: a question with two or more answers): plates the game takes by touch only
// (S_isTouch; a second touch on the same plate decides). While one is up (mState 1 TOUCH_WAIT / 2 TOUCH_CHECK) the
// d-pad / stick steps through the plates - the game's own highlight (SetSelectedColor) - and A decides: mDecide @0x30 =
// the plate, mState @0x34 = 3 (WAIT) and the decide sound, as EventChoice.TouchCheck does on the confirming touch. The
// menu layer keeps out (it tapped a corner button instead, a Day 2 run 2026-11-30).
// ---- Tin Pin Slammer (BeBadge_Scene_Game; 2026-12-05 audit). The match is the game's own on a gamepad: with no touch
// (MGTouchControl idle) TSK_Badge.S_Pen reads the left stick (GetAnalogStickPos 0,0) - pushed, the pin is pulled back;
// let go, it slashes - and the first special's crosshair follows the stick (S_MainSpecialMeteo, mIsJoyStickCtrl). Missing were
// the specials (the words above: d-pad up / right / down, the arrows the game's own rules page shows) and quiet from the
// menu layer, whose d-pad, stick and A drove a highlight over the match's UI. Also kept from the game while a match
// runs: R (TSK_Badge.UpdateControllMode: held, the pin goes to the Joy-Con pointer - the gyro's), X and ZR (the
// crosshair to the pointer / a touch). g_tp_frame: the last frame the player's pin asked for its specials.
static volatile uint64_t g_tp_frame;
static _Atomic uint32_t g_tp_pending;  // d-pad presses for the specials, taken by the player's pin: 1 up 2 right 4 down
static bool tinpin_live(uint64_t f) { return g_tp_frame && f - g_tp_frame <= 90; }  // (1.5 s: a pin knocked off / back on stays a match)
// (debug) TWEWY_LOG_TINPIN=1: every 15 frames the pins' places on the board (TSK_Badge.pos @0x60, state @0x3C, is_my
// @0xED) - for scripted test matches to aim (twewy-test/tinpin.sh)
static struct { uint64_t badge, f; float x, y; int st; bool my; } g_tp_pins[8];
static void tinpin_note(uint64_t badge, uint64_t f) {
    static int on = -1;
    if (on < 0) on = getenv("TWEWY_LOG_TINPIN") != NULL;
    if (!on || !badge) return;
    int k = -1;
    for (int i = 0; i < 8; i++) if (g_tp_pins[i].badge == badge || (k < 0 && f - g_tp_pins[i].f > 30)) { k = i; if (g_tp_pins[i].badge == badge) break; }
    if (k < 0) return;
    const float *pos = (const float *)(uintptr_t)(badge + 0x60);
    g_tp_pins[k].badge = badge, g_tp_pins[k].f = f, g_tp_pins[k].x = pos[0], g_tp_pins[k].y = pos[1];
    g_tp_pins[k].st = *(int32_t *)(uintptr_t)(badge + 0x3C), g_tp_pins[k].my = *(uint8_t *)(uintptr_t)(badge + 0xED);
    static uint64_t last;
    if (!g_tp_pins[k].my || f - last < 15) return;
    last = f;
    char line[256];
    int n = snprintf(line, sizeof line, "[twewy] tin pin pos f%llu: me %.0f,%.0f st %d |", (unsigned long long)f, pos[0], pos[1], g_tp_pins[k].st);
    for (int i = 0; i < 8 && n < (int)sizeof line - 40; i++)
        if (g_tp_pins[i].badge && !g_tp_pins[i].my && f - g_tp_pins[i].f <= 5)
            n += snprintf(line + n, sizeof line - n, " foe %.0f,%.0f st %d", g_tp_pins[i].x, g_tp_pins[i].y, g_tp_pins[i].st);
    LOG("%s\n", line);
}
static void tinpin_special(Cpu *c, uint32_t bit, const char *name) {
    uint64_t badge = c->x[19];
    if (bit == 1) tinpin_note(badge, renderer_present_count());
    if (!badge || !*(uint8_t *)(uintptr_t)(badge + 0xED)) return;  // (an opponent's pin: its own AI)
    uint64_t f = renderer_present_count();
    if (!tinpin_live(f)) LOG("[twewy] tin pin: match live (stick: pull back and let go to slash; d-pad up / right / down: "
                             "specials 1 / 2 / 3)\n");
    g_tp_frame = f;
    if (atomic_fetch_and(&g_tp_pending, ~bit) & bit) {
        c->x[0] = 1;
        LOG("[twewy] tin pin: %s\n", name);
    }
}
TWEWY_HOOK void twewy_tinpin_meteor(Cpu *c) { tinpin_special(c, 1, "special 1 (d-pad up)"); }
TWEWY_HOOK void twewy_tinpin_hammer(Cpu *c) { tinpin_special(c, 2, "special 2 (d-pad right)"); }
TWEWY_HOOK void twewy_tinpin_needle(Cpu *c) { tinpin_special(c, 4, "special 3 (d-pad down)"); }

// ---- The final boss's pin (Boss06BadgeEffect: the player pin glows and waits to be touched - a touch or the pointer's
// click within 129 of it). A face button press while it waits touches it. g_fp_frame: the last frame it asked.
static volatile uint64_t g_fp_frame, g_fp_press;
TWEWY_HOOK void twewy_final_pin(Cpu *c) {
    uint64_t f = renderer_present_count();
    if (!g_fp_frame || f - g_fp_frame > 30) LOG("[twewy] final boss: the pin waits for a touch - A / B / X / Y touches it\n");
    g_fp_frame = f;
    if (!(c->x[0] & 1) && g_fp_press && f - g_fp_press <= 10) {
        c->x[0] = 1;
        g_fp_press = 0;
        LOG("[twewy] final boss: pin touched (pad)\n");
    }
}

// ---- The final boss's partner chances (Draco Cantus, BattleFieldDragon.TouchCheck): at three of its HP marks the camera
// pans up to the captured partners and one of them glows; for a few seconds the game waits for that partner's touch,
// anywhere on the screen - Shiki's a tap, Beat's a press held half a second, Joshua's a slash upward. Missed, the dragon
// gets a tenth of its HP back. A gamepad makes none of them: while a chance waits, A / B / X / Y makes the glowing
// partner's (tools/patches.py: after TouchCheck's calls of BattleTouch.get_TouchCommand and PsychicUtility.IsSlashDir).
// g_ch_frame: the last frame it asked; g_ch_press: the press not used yet (twewy_filter_buttons); g_ch_held: still held.
static volatile uint64_t g_ch_frame, g_ch_press;
static volatile bool g_ch_held, g_ch_slash;
static volatile int g_ch_who = -1;
static bool chance_live(uint64_t f) { return g_ch_frame && f - g_ch_frame <= 5; }
static bool chance_pressed(uint64_t f) { return g_ch_press && f - g_ch_press <= 60; }
TWEWY_HOOK void twewy_chance_check(Cpu *c) {  // (wrap: BattleFieldDragon.TouchCheck - x0 = this, TargetPartnerID @0xC8)
    static const char *const name[3] = {"Shiki's (a tap)", "Beat's (a press held half a second)", "Joshua's (a slash upward)"};
    uint64_t f = renderer_present_count(), self = c->x[0];
    int who = self >= GUEST_LO && self < GUEST_HI ? *(const int32_t *)(uintptr_t)(self + 0xC8) : -1;
    if (!chance_live(f) || who != g_ch_who) {
        g_ch_press = 0, g_ch_slash = false;
        LOG("[twewy] final boss: %s chance - the camera is on the captured partners; A / B / X / Y takes it\n",
            who >= 0 && who < 3 ? name[who] : "a partner's");
    }
    g_ch_frame = f, g_ch_who = who;
}
TWEWY_HOOK void twewy_chance_tap(Cpu *c) {  // (Shiki's: TouchCommand 2 - a tap)
    if (!chance_pressed(renderer_present_count())) return;
    c->x[0] = 2, g_ch_press = 0;
    LOG("[twewy] final boss: Shiki's chance taken (pad: a tap)\n");
}
TWEWY_HOOK void twewy_chance_hold(Cpu *c) {  // (Beat's: TouchCommand 6 - a press - every frame for half a second)
    static uint64_t said;
    uint64_t f = renderer_present_count();
    if (!g_ch_press || (f - g_ch_press > 45 && !g_ch_held)) return;
    c->x[0] = 6;
    if (said != g_ch_press) said = g_ch_press, LOG("[twewy] final boss: Beat's chance - the pad holds a press for him\n");
}
TWEWY_HOOK void twewy_chance_slash(Cpu *c) {  // (Joshua's: TouchCommand 4 - a slash ..)
    g_ch_slash = chance_pressed(renderer_present_count());
    if (g_ch_slash) c->x[0] = 4;
}
TWEWY_HOOK void twewy_chance_slash_dir(Cpu *c) {  // (.. upward: PsychicUtility.IsSlashDir(the slash, 1))
    if (!g_ch_slash) return;
    c->x[0] = 1, g_ch_slash = false, g_ch_press = 0;
    LOG("[twewy] final boss: Joshua's chance taken (pad: a slash upward)\n");
}

// ---- Movies' SKIP (MovieSkip; 2026-12-05 audit): handheld, the SKIP button shows on a touch and skips on a touch on it.
// Its handheld checks answer no (tools/patches.py after_call): the TV mode's way - any button shows it, B skips.
TWEWY_HOOK void twewy_movie_tv(Cpu *c) {
    static uint64_t last;
    uint64_t f = renderer_present_count();
    if (!last || f - last > 300) LOG("[twewy] movie: any button shows SKIP, B skips\n");
    last = f;
    c->x[0] = 0;
}
// ---- The mission mail (FieldEventMail.S_isEventMail): with a controller it opens on GetButtonDown("Mission"), a word no
// button table binds. Y while walking the field (g_mail_press, twewy_filter_buttons) answers it.
static volatile uint64_t g_mail_press;
TWEWY_HOOK void twewy_mail_button(Cpu *c) {
    uint64_t f = renderer_present_count();
    if (!(c->x[0] & 1) && g_mail_press && f - g_mail_press <= 10) {
        c->x[0] = 1;
        g_mail_press = 0;
        LOG("[twewy] field: Y opens the mission mail\n");
    }
}

// ---- Unity's GPU memory heap Free of an offset it never allocated (tools/patches.py, 0x70011f12b0): skipped, logged.
// x19 = the heap, w20 = the offset, x30 = the caller; the map's buckets @0x148 (count @0x150): the original would have
// freed (offset, the word after them).
TWEWY_HOOK void twewy_unity_heap_badfree(Cpu *c) {
    static uint64_t n;
    n++;
    if (n > 60 && (n & (n - 1))) return;
    uint64_t heap = c->x[19], buckets = heap >= GUEST_LO && heap < GUEST_HI ? *(uint64_t *)(uintptr_t)(heap + 0x148) : 0;
    uint64_t count = *(uint64_t *)(uintptr_t)(heap + 0x150);
    uint32_t garbage = buckets ? *(uint32_t *)(uintptr_t)(buckets + count * 8 + 4) : 0;
    LOG("[twewy] gpu heap: Free #%llu of offset %#x it never allocated (heap %llx, frame %llu) - skipped; the original "
        "would have freed %#x bytes there. callers: %llx",
        (unsigned long long)n, (uint32_t)c->x[20], (unsigned long long)heap, (unsigned long long)renderer_present_count(),
        garbage, (unsigned long long)c->x[30]);
    uint64_t fp = c->x[29];
    for (int i = 0; i < 10 && fp >= GUEST_LO && fp + 16 <= GUEST_HI && !(fp & 7); i++) {
        uint64_t next = *(uint64_t *)(uintptr_t)fp, lr = *(uint64_t *)(uintptr_t)(fp + 8);
        LOG(" %llx", (unsigned long long)lr);
        if (next <= fp) break;
        fp = next;
    }
    LOG("\n");
    // Called from Unity's free-by-GPU-address (0x70011f1688, return 0x70011f1718): its x21 (the address) and x19 (the
    // memory manager) are saved in this frame (Free's prologue: x21 @sp+0x28, x19 @sp+0x38). Every heap of the manager
    // (lists @0x3ba0 and @0x3bb8; node: next @8, heap @0x10; the heap starts with its NVNmemoryPool) with its range, and
    // whether the address is allocated in a heap other than the one it was freed from.
    if (c->x[30] != 0x70011f1718ull) return;
    uint64_t addr = *(uint64_t *)(uintptr_t)(c->sp + 0x28), mgr = *(uint64_t *)(uintptr_t)(c->sp + 0x38);
    LOG("[twewy] gpu heap:   address %llx (manager %llx)\n", (unsigned long long)addr, (unsigned long long)mgr);
    if (mgr < GUEST_LO || mgr >= GUEST_HI) return;
    for (int list = 0; list < 2; list++) {
        uint64_t head = mgr + (list ? 0x3bb8 : 0x3ba0), node = *(uint64_t *)(uintptr_t)(head + 8);
        for (int k = 0; k < 64 && node && node != head && node >= GUEST_LO && node < GUEST_HI; k++) {
            uint64_t h = *(uint64_t *)(uintptr_t)(node + 0x10);
            if (h < GUEST_LO || h >= GUEST_HI) break;
            uint64_t host = *(uint64_t *)(uintptr_t)h, base = 0, size = 0;  // (NvnPool: storage, size)
            if (host) base = ((uint64_t *)(uintptr_t)host)[0], size = ((uint64_t *)(uintptr_t)host)[1];
            int in = addr >= base && addr < base + size, found = 0;
            uint64_t bk = *(uint64_t *)(uintptr_t)(h + 0x148), bn = *(uint64_t *)(uintptr_t)(h + 0x150);
            uint32_t empty = *(uint32_t *)(uintptr_t)(h + 0x13c), del = *(uint32_t *)(uintptr_t)(h + 0x134), sz = 0;
            if (in && bk >= GUEST_LO && bk < GUEST_HI && bn < (1u << 24))
                for (uint64_t i = 0; i < bn; i++) {
                    uint32_t key = ((uint32_t *)(uintptr_t)bk)[2 * i];
                    if (key != empty && key != del && key == (uint32_t)(addr - base)) { found = 1, sz = ((uint32_t *)(uintptr_t)bk)[2 * i + 1]; break; }
                }
            LOG("[twewy] gpu heap:   list %d heap %llx pool %llx..%llx%s%s (size %#x)%s\n", list, (unsigned long long)h,
                (unsigned long long)base, (unsigned long long)(base + size), in ? " CONTAINS it" : "", found ? ", ALLOCATED there" : "",
                sz, h == c->x[19] ? " <- freed from" : "");
            node = *(uint64_t *)(uintptr_t)(node + 8);
        }
    }
}

TWEWY_HOOK uint64_t twewy_filter_buttons(uint64_t b) {
    uint64_t f = renderer_present_count();
    pthread_mutex_lock(&g_button_lock);
    bool kw_live = f - g_kw_frame <= 20;
    bool go_live = f - g_go_frame <= 5 && g_go_obj;
    bool kwb_live = f - g_kwb_frame <= 3;  // (the badge phase: A passes - the game's Fire1 - and touches it)
    bool tp_live = tinpin_live(f);  // (a Tin Pin match: the game's own controls, see twewy_tinpin_*)
    int cur = g_field_free || g_battle_live || g_battle_paused || g_scan || g_tut_live || g_choice_live || kw_live || kwb_live || go_live || tp_live ? -1 : nav_pick(f);
    if (cur >= 0 && g_buttons[cur].obj != g_nav_obj) {
        g_nav_obj = g_buttons[cur].obj;
        float hr[4];
        touch_rect(&g_buttons[cur], hr);
        if (!(badge_live(f) && badge_glide(f))) LOG("[twewy] menu: highlight \"%s\" at %.0f,%.0f %.0fx%.0f\n", g_buttons[cur].name ? g_buttons[cur].name : "?",
            hr[0] + hr[2] / 2, hr[1] + hr[3] / 2, hr[2], hr[3]);
    }
    uint64_t pressed = b & ~g_prev_b;
    g_prev_b = b;
    if (tp_live) {  // (Tin Pin: the specials from the d-pad; R / X / ZR kept from the game - the pointer's there)
        uint32_t sp = (pressed & BIT(13) ? 1 : 0) | (pressed & BIT(14) ? 2 : 0) | (pressed & BIT(15) ? 4 : 0);
        if (sp) atomic_fetch_or(&g_tp_pending, sp);
        b &= ~(BIT(2) | BIT(7) | BIT(9));
    } else if (atomic_load(&g_tp_pending)) atomic_store(&g_tp_pending, 0);
    if (g_fp_frame && f - g_fp_frame <= 5 && (pressed & (BIT(0) | BIT(1) | BIT(2) | BIT(3)))) g_fp_press = f;  // (twewy_final_pin)
    if (chance_live(f)) {  // (the final boss's partner chance: A / B / X / Y are the glowing partner's - twewy_chance_*)
        const uint64_t face = BIT(0) | BIT(1) | BIT(2) | BIT(3);
        if (pressed & face) g_ch_press = f;
        g_ch_held = (b & face) != 0;
        b &= ~face, pressed &= ~face;
    }
    // (Y: the mission mail - twewy_mail_button; with a talk bubble up Y talks to the partner instead, below)
    if (g_field_free && (pressed & BIT(3)) && !(g_talk_seen && f - g_talk_seen <= 3)) g_mail_press = f;
    // Minus held + L3: the F9 frame capture (data/build/f9_<frame>/: every render pass + the draws in the log) - for the
    // player to grab a glitch as it happens, with a pad only (2026-12-02). Neither button is the game's.
    if ((b & BIT(11)) && (pressed & BIT(4))) {
        extern void vk_rec_request(void);  // (the flight recorder's last 5 s first: device.c, build/rec_<frame>/)
        vk_rec_request();
        FILE *cf = fopen("/tmp/larecomp-f9", "w");
        if (cf) fclose(cf);
        LOG("[twewy] pad: frame capture + last 5 s of frames requested (Minus + L3)\n");
    }
    if (card_live(f)) {  // (the fusion card game: see twewy_cardgame_update)
        int n = 0, idx[24];
        float cx[24], cy[24], rc[24][4];
        // The cards' rectangles (SpriteButton.GetButtonRect) come out of the battle's camera, not the one the cards are drawn
        // by: through the menus' mapping they sat off by an amount that changes with the battle ((-165,-141), (-256,-33) touch
        // px in two A-East battles 2026-12-02: cards "off screen", the box beside the cards). Shiki's game: its question
        // card (the top-most; cQuestionCardPos, fixed) is always drawn at 640,160 - the others are moved by the same amount
        // and it is no target. Other games: the cards' mean to the screen's middle (their layouts are symmetric).
        float mx = 0, my = 0;
        for (int i = 0; i < g_nbuttons && n < 24; i++) {
            const TwButton *bt = &g_buttons[i];
            if (!bt->name || !strstr(bt->name, "1Card(Clone)") || !live(bt, f)) continue;
            touch_rect(bt, rc[n]);
            cx[n] = rc[n][0] + rc[n][2] / 2, cy[n] = rc[n][1] + rc[n][3] / 2;
            mx += cx[n], my += cy[n];
            idx[n++] = i;
        }
        int qk = -1;
        if (n >= 3 && strstr(g_buttons[idx[0]].name, "Siki1Card"))
            for (int k = 0; k < n; k++) if (qk < 0 || cy[k] < cy[qk]) qk = k;
        if (n >= 2) {
            float dx = 640 - mx / n, dy = 360 - my / n;
            if (qk >= 0) dx = 640 - cx[qk], dy = 160 - cy[qk];
            static uint64_t slog_f;
            if (getenv("TWEWY_LOG_CARDS") && f - slog_f >= 20) {
                slog_f = f;
                LOG("[twewy] cardpos f%llu shift %.0f,%.0f over %d cards\n", (unsigned long long)f, dx, dy, n);
            }
            int m = 0;
            for (int k = 0; k < n; k++) {
                rc[k][0] += dx, rc[k][1] += dy, cx[k] += dx, cy[k] += dy;
                if (k == qk || cx[k] < 0 || cx[k] > 1280 || cy[k] < 0 || cy[k] > 720) continue;
                idx[m] = idx[k], cx[m] = cx[k], cy[m] = cy[k], memcpy(rc[m], rc[k], sizeof rc[k]);
                m++;
            }
            n = m;
        }
        static uint64_t clog_f;
        if (getenv("TWEWY_LOG_CARDS") && f - clog_f >= 20) {  // (debug: every card button's rectangle, every 20 frames)
            clog_f = f;
            for (int i = 0; i < g_nbuttons; i++) {
                const TwButton *bt = &g_buttons[i];
                if (!bt->name || !strstr(bt->name, "1Card(Clone)") || !live(bt, f)) continue;
                LOG("[twewy] cardpos f%llu obj %llx raw %.1f,%.1f %.1fx%.1f\n", (unsigned long long)f, (unsigned long long)bt->obj, bt->x, bt->y, bt->w, bt->h);
            }
        }
        if (n && f - g_card_cards_frame > 30) {  // (once a card game: each card's rectangle, raw and as touch coordinates)
            for (int k = 0; k < n; k++) {
                const TwButton *bt = &g_buttons[idx[k]];
                LOG("[twewy] card game: card %d \"%s\" raw %.1f,%.1f %.1fx%.1f%s -> touch %.0f,%.0f %.0fx%.0f\n", k, bt->name,
                    bt->x, bt->y, bt->w, bt->h, bt->rect ? " (screen)" : "", rc[k][0], rc[k][1], rc[k][2], rc[k][3]);
            }
        }
        if (n) g_card_cards_frame = f;
        int sel = -1;
        for (int k = 0; k < n; k++) if (g_buttons[idx[k]].obj == g_card_sel_obj) sel = k;
        if (sel < 0 && n) {  // (the leftmost card first)
            sel = 0;
            for (int k = 1; k < n; k++) if (cx[k] < cx[sel] - 5 || (fabsf(cx[k] - cx[sel]) <= 5 && cy[k] < cy[sel])) sel = k;
        }
        const uint64_t lf = BIT(12) | BIT(16), up = BIT(13) | BIT(17), rt = BIT(14) | BIT(18), dn = BIT(15) | BIT(19);
        if (n > 1 && (pressed & (lf | up | rt | dn))) {  // (the nearest card that way; at the edge, round to the other end)
            float dx = (pressed & lf) ? -1 : (pressed & rt) ? 1 : 0, dy = (pressed & up) ? -1 : (pressed & dn) ? 1 : 0;
            int best = -1; float bs = 1e30f;
            for (int k = 0; k < n; k++) {
                if (k == sel) continue;
                float ex = cx[k] - cx[sel], ey = cy[k] - cy[sel], along = ex * dx + ey * dy, across = fabsf(ex * dy - ey * dx);
                if (along <= 10) continue;
                float sc = along + 2 * across;
                if (sc < bs) bs = sc, best = k;
            }
            if (best < 0) {  // (wrap: the farthest card the other way)
                float far = -1e30f;
                for (int k = 0; k < n; k++) { float a = -((cx[k] - cx[sel]) * dx + (cy[k] - cy[sel]) * dy); if (k != sel && a > far) far = a, best = k; }
            }
            if (best >= 0) sel = best;
            LOG("[twewy] card game: card %d of %d at %.0f,%.0f\n", sel, n, cx[sel], cy[sel]);
        }
        if (sel >= 0) {
            g_card_sel_obj = g_buttons[idx[sel]].obj;
            memcpy(g_card_box, rc[sel], sizeof g_card_box), g_card_box_frame = f;
            if ((pressed & BIT(0)) && !g_tap_left) {
                TouchPoint tp = {(int)cx[sel], (int)cy[sel], 7};
                touch_set(1, &tp);
                g_tap_left = 3;
                LOG("[twewy] card game: A taps card %d at %.0f,%.0f\n", sel, cx[sel], cy[sel]);
            }
        }
        // (A, X, Y, L/R/ZL/ZR, R3 and the directions: the card game's - the battle's pin taps landed on the cards)
        const uint64_t own = BIT(0) | BIT(2) | BIT(3) | BIT(5) | BIT(6) | BIT(7) | BIT(8) | BIT(9) | lf | up | rt | dn;
        if (n) b &= ~own, pressed &= ~own;
    }
    if (kwb_live && (pressed & BIT(0))) g_kwb_a = f;
    if (go_live) {  // (the game over menu: rows top to bottom, the game's cursor CursorID @0xA0)
        int32_t *cid = (int32_t *)(uintptr_t)(g_go_obj + 0xA0);
        int n = g_go_n > 0 ? g_go_n : 5;
        if (pressed & (BIT(12) | BIT(13) | BIT(14) | BIT(15))) {
            int d = (pressed & BIT(13)) ? -1 : (pressed & BIT(15)) ? 1 : 0;  // (up / down)
            if (d) {  // (rows 0 retry, 1 change pins and retry, 2 retry at Easy, 3 escape, 4 quit to the title: the greyed-out ones skipped -
                      // IsEnableChangeBadge @0xA6, IsEnableEscape @0xA5, IsContinueEnable @0xA4 for the retries)
                const uint8_t *g = (const uint8_t *)(uintptr_t)g_go_obj;
                int v = *cid;
                for (int k = 0; k < n; k++) {
                    v += d; if (v < 0) v = n - 1; if (v >= n) v = 0;
                    bool ok = v == 4 || (v == 3 && g[0xA5]) || (v == 1 && g[0xA6] && g[0xA4]) || ((v == 0 || v == 2) && g[0xA4]);
                    if (ok) break;
                }
                *cid = v;
                LOG("[twewy] game over menu: cursor %d\n", v);
            }
            b &= ~(BIT(12) | BIT(13) | BIT(14) | BIT(15));
        }
        bool chose = false;
        if ((pressed & BIT(0)) && !g_tap_left && *cid >= 0) {  // (its row's own button - Btl_GameOver ..._<row>: a player's game
            // over had no rectangles recorded (g_go_n 0) and A chose nothing; the buttons are there every time)
            char want[16];
            snprintf(want, sizeof want, ")_%d ", *cid);
            for (int i = 0; i < g_nbuttons && !chose; i++) {
                const TwButton *bt = &g_buttons[i];
                if (!bt->name || f - bt->frame > 5 || !strstr(bt->name, "Btl_GameOver") || !strstr(bt->name, want)) continue;
                float r[4];
                touch_rect(bt, r);
                TouchPoint tp = {(int)(r[0] + r[2] / 2), (int)(r[1] + r[3] / 2), 7};
                if (tp.x < 0 || tp.x >= 1280 || tp.y < 0 || tp.y >= 720) continue;
                touch_set(1, &tp);
                g_tap_left = 3, chose = true;
                LOG("[twewy] game over menu: A chooses row %d - its button at %d,%d\n", *cid, tp.x, tp.y);
            }
        }
        if (!chose && (pressed & BIT(0)) && !g_tap_left && *cid >= 0 && *cid < g_go_n) {
            // the rows sorted by height: CursorID's row is the cid-th from the top
            float ys[8]; int order[8];
            for (int i = 0; i < g_go_n; i++) ys[i] = g_go_rect[i][1], order[i] = i;
            for (int i = 0; i < g_go_n; i++) for (int j = i + 1; j < g_go_n; j++) if (ys[order[j]] < ys[order[i]]) { int t = order[i]; order[i] = order[j]; order[j] = t; }
            const float *r = g_go_rect[order[*cid]];
            TouchPoint tp = {(int)((r[0] + r[2] / 2) * 1.125f + 83.1f), (int)((r[1] + r[3] / 2) * 1.125f - 17.5f), 7};
            touch_set(1, &tp);
            g_tap_left = 3;
            LOG("[twewy] game over menu: A chooses row %d (%d,%d)\n", *cid, tp.x, tp.y);
        }
    }
    if ((pressed & BIT(2)) && getenv("TWEWY_LOG_TICON")) LOG("[twewy] X pressed: pin offered %llu frames ago\n", (unsigned long long)(f - g_tb_frame));
    // (the game asks once per talk line - its next touch: X arms it until the talk's next ask, seconds later, and is
    // kept from the game; the talk's pin prompt was seen this talk)
    // (the game asks only on a press - its Fire1, A: X arms the answer and makes that press itself, for 3 frames; A alone
    // at the pin's prompt goes on without imprinting, as a touch beside the pin does)
    // (2026-12-01: X alone imprints - X is the game's A while held, with the answer armed: the game asks the pin on that
    // press (twewy_talkend_badge answers yes within 20 frames). It touched the pin instead, and the game asks only on A:
    // X went on to the next line without imprinting, and X+A was needed)
    static int x_fire;
    if (!g_field_free && !g_battle_live && !g_battle_paused && cur < 0 && !g_scan && !g_choice_live && !kw_live && !kwb_live &&
        !shop_live(f) && !badge_live(f) && (pressed & BIT(2))) {
        g_tb_x = f, x_fire = 1;
        LOG("[twewy] talk: X - imprint armed (an A press for the game)\n");
    }
    if (x_fire) {
        if (b & BIT(2)) b = (b & ~BIT(2)) | BIT(0);
        else x_fire = 0;
    }
    if (f != g_last_frame) {  // (once per game frame: the tap's finger)
        g_last_frame = f;
        if (g_tap_left > 0 && --g_tap_left == 0) touch_set(0, NULL);
        if (g_esc_burst > 0) {  // (the pause's escape taps: 3 frames down, 3 up)
            g_esc_burst--;
            if (!g_battle_paused || go_live) g_esc_burst = 0, touch_set(0, NULL);
            else if (g_esc_burst % 6 >= 3) { TouchPoint p = {640, 447, 7}; touch_set(1, &p); }
            else touch_set(0, NULL);
        }
        if (g_carry && !badge_live(f) && !shop_live(f)) { finger(false, 0, 0); g_carry = 0; }
        if (g_carry) {
            g_carry_t++;
            if (g_carry == 1) {  // (still on the pin: the game takes it for a drag after 8 frames without moving)
                finger(true, g_carry_x, g_carry_y);
                if (g_carry_t >= 14) {
                    if (g_badge_catch || g_shop_catch) {
                        g_carry = g_carry_auto ? 3 : 2, g_carry_settle = 0;
                        LOG("[twewy] pins menu: pin picked up at %.0f,%.0f\n", g_carry_x, g_carry_y);
                    }
                    else { finger(false, 0, 0); g_carry = 0; LOG("[twewy] pins menu: nothing to pick up at %.0f,%.0f\n", g_carry_x, g_carry_y); }
                }
            } else {  // (drawn to the highlight - or back - 24 px a frame; put down 6 frames after arriving)
                float tx = g_carry_back ? g_carry_sx : g_carry_auto ? g_carry_dx : g_nav_x;
                float ty = g_carry_back ? g_carry_sy : g_carry_auto ? g_carry_dy : g_nav_y;
                float dx = tx - g_carry_x, dy = ty - g_carry_y, l = sqrtf(dx * dx + dy * dy);
                if (l > 24) g_carry_x += dx / l * 24, g_carry_y += dy / l * 24;
                else g_carry_x = tx, g_carry_y = ty;
                finger(true, g_carry_x, g_carry_y);
                if (g_carry == 3 && l <= 24 && ++g_carry_settle >= 6) {
                    finger(false, 0, 0);
                    g_carry = 0;
                    if (!g_carry_back && !g_carry_auto && g_nav_obj == 0xE000000000000010ull)  // (on the Pins bin)
                        g_bin_return = true, g_bin_rx = g_carry_sx, g_bin_ry = g_carry_sy;
                    LOG("[twewy] pins menu: pin put down at %.0f,%.0f%s\n", g_carry_x, g_carry_y, g_carry_back ? " (back)" : "");
                }
            }
        }
        if (g_battle_live && g_pin_repeat >= 0 && !g_gest_n && !g_hold && !g_drag_rest && !g_pq_n) {  // (held: again)
            if (!g_pin_repeat_held) g_pin_repeat = -1;
            else if (++g_pin_repeat_gap >= 8 && (pins_accepting() || g_pin_repeat == PARTNER_K)) {
                g_pin_repeat_gap = 0;
                if (g_pin_repeat < g_ndeck || (g_pin_repeat == PARTNER_K && g_partner_pin)) pin_gesture(g_pin_repeat, g_pin_repeat_bit);
            }
        }
        if (g_battle_live && g_pin_pending >= 0 && --g_pin_pending_t <= 0) {
            // (F8, 2026-12-06: the queue drain's own condition - a pending gesture must not fire into a running one
            // (BUG-002). While Neku is busy it waits, trying every 4 frames, dropped with a log after 150 - ZL's policy)
            if (!g_gest_n && !g_hold && pr_settled()) {
                // (BUG-083, 2026-12-06: F3's badge resolution - resolve the pin by the badge it was made for, not the
                // slot it waited in: the deck reorders (battle_deck), and a stale slot now holds another pin or none)
                int cur = -1;
                for (int i = 0; i < g_ndeck; i++)
                    if (g_deck[i].badge == g_pin_pending_badge) { cur = i; break; }
                if (cur < 0) LOG("[twewy] battle: set-switch pending dropped - the pin left the deck\n");
                else pin_gesture(cur, g_pin_pending_bit);
                g_pin_pending = -1;
            } else if (renderer_present_count() >= g_pin_pending_at + 150) {
                g_pin_pending = -1;
                LOG("[twewy] battle: set-switch pending dropped - Neku stayed busy 150 frames\n");
            } else g_pin_pending_t = 4;
        }
        if (g_battle_live && g_partner_wait_until && !g_gest_n && !g_hold && g_partner_pin) {
            // (BUG-081, 2026-12-06: the fire condition matches F1's own premise (!g_drag_rest && pr_settled(), 4180) -
            // a parked ZL must not fire while the previous press is still unresolved (it would close that press via
            // pin_press_begin and clear its gate). While Neku is busy the ZL simply waits; pr_settled() caps at 150
            // frames, so the parked press can never hang - it fires or the drop below says so.)
            if (partner_ready() && !g_drag_rest && pr_settled()) { g_partner_wait_until = 0; pin_gesture(PARTNER_K, BIT(8)); }
            else if (renderer_present_count() >= g_partner_wait_until) {
                g_partner_wait_until = 0;
                LOG("[twewy] battle: ZL - the partner press stayed parked 150 frames, dropped\n");
            }
        }
        if (g_battle_live && g_pq_n > 0 && !g_gest_n && !g_hold && !g_drag_rest && g_pin_pending < 0 && pr_settled()) {
            uint64_t f = renderer_present_count();
            if (pins_accepting() || f - g_pq[0].at >= 180) {
                int j = g_pq[0].j;
                uint64_t badge = g_pq[0].badge, bit = g_pq[0].bit, at = g_pq[0].at;
                memmove(&g_pq[0], &g_pq[1], (size_t)(--g_pq_n) * sizeof g_pq[0]);
                g_pin_wait = g_pq_n ? g_pq[0].j : -1;
                // (F3, 2026-12-06: the deck reorder-compacts (battle_deck) - resolve the pin by its badge, not the slot
                // it waited in: that slot may now hold another pin, or none)
                int cur = -1;
                for (int i = 0; i < g_ndeck; i++)
                    if (g_deck[i].badge == badge) { cur = i; break; }
                // (Neku not asking the pins for 3 s - a long sword combo, knocked down: the game boots none until he
                // does, BattleManager.CheckBootBadge being the only way in, so a gesture now is lost: dropped, said so)
                if (cur < 0) LOG("[twewy] battle: pin %d's press dropped - the pin left the deck\n", j);
                else if (!pins_accepting()) LOG("[twewy] battle: pin %d's press dropped - Neku couldn't take a pin for 3 s\n", cur);
                else {
                    if (f - at > 2) LOG("[twewy] battle: pin %d's press made after %llu frames in line\n", cur, (unsigned long long)(f - at));
                    pin_gesture(cur, bit);
                }
            }
        }
        if (g_battle_live && !cards_up(renderer_present_count())) battle_finger_frame(g_stick_lx, g_stick_ly), pin_press_watch();
        if (g_scan_tap) {
            int t = g_scan_tap++;
            if (t <= 3 || (t >= 5 && t <= 12)) { TouchPoint p = {(int)g_cur_x, (int)g_cur_y, t <= 3 ? 7 : 8}; touch_set(1, &p); }
            else touch_set(0, NULL);
            if (t > 12) g_scan_tap = 0;
        }
    }
    static bool talk_hold;  // (the A that talked is kept from the game until let go: no Fire1 press after it)
    // (A: a talk icon up - the game shows them only near Neku; their mPos stays 0 - the event mark first (anim 5 THIS,
    // 4 ICON: the "!!" on Hachiko's statue), then a keyword (2/3), then a talk (0/1))
    int ticon = -1;
    bool human_a = false;
    // (the talk paths below all stay out during a scan: its A is the scan-tap alone - BUG-012, one press
    // tapping a Noise AND opening the talk: the real game cannot do both)
    if (!g_scan && !g_scan_seq && g_field_free && (pressed & BIT(0))) {  // (the person / thing nearest Neku's head that one can talk to now)
        float bd = 1e30f;
        int bi = -1;
        for (int i = 0; i < MAX_HUMANS; i++) {
            if (!g_human[i].obj || f - g_human[i].frame > 3) continue;
            float dx = g_human[i].x - g_neku_hx, dy = g_human[i].y - g_neku_hy;
            if (dx * dx + dy * dy < bd) bd = dx * dx + dy * dy, bi = i;
        }
        if (bi >= 0) {
            g_human_a = f, g_human_a_obj = g_human[bi].obj, human_a = true;
            talk_hold = true;
            LOG("[twewy] field: A - talkable %llx at %.0f,%.0f (Neku %.0f,%.0f)\n", (unsigned long long)g_human[bi].obj, g_human[bi].x,
                g_human[bi].y, g_neku_hx, g_neku_hy);
        }
    }
    if (!g_scan && !g_scan_seq && g_field_free && (pressed & BIT(0)) && !human_a) {
        static const int rank[6] = {1, 1, 2, 2, 3, 3};
        int br = 0;
        for (int i = 0; i < MAX_TICONS; i++) {
            if (!g_ticon[i].frame || f - g_ticon[i].frame > 3) continue;
            int r = g_ticon[i].anm >= 0 && g_ticon[i].anm < 6 ? rank[g_ticon[i].anm] : 1;
            if (r > br) br = r, ticon = i;
        }
        if (ticon >= 0) {
            g_ticon_a = f, g_ticon_a_id = g_ticon[ticon].id;
            talk_hold = true;
            LOG("[twewy] field: A - talk icon %d at %.0f,%.0f (Neku %.0f,%.0f)\n", g_ticon[ticon].id, g_ticon[ticon].x,
                g_ticon[ticon].y, g_neku_hx, g_neku_hy);
        }
    }
    if (!g_scan && !g_scan_seq && g_field_free && ticon < 0 && !(human_a && !(pressed & BIT(3))) && (pressed & (BIT(0) | BIT(3))) && g_talk_seen && f - g_talk_seen <= 3) {  // (R1, BUG-011: no talk during the battle sequence - the stray-A dialog over ToBattle)
        g_talk_a = f;          // (a bubble is up: this A - or Y - talks: twewy_talk_touch_*)
        talk_hold = true;
        bool neku = g_talk_seen_who[0] && f - g_talk_seen_who[0] <= 3, partner = g_talk_seen_who[1] && f - g_talk_seen_who[1] <= 3;
        g_talk_a_who = (pressed & BIT(0)) ? (neku ? 0 : 1) : (partner ? 1 : 0);
    }
    if (!(b & (BIT(0) | BIT(3)))) talk_hold = false;
    if (talk_hold) b &= ~(BIT(0) | BIT(3));
    // (A with nothing to talk to stays out of the game in the free field: its Fire1 is the TV mode's pointer press -
    // Neku walked off toward the hidden pointer, at Hachiko's statue, Day 2)
    if (g_field_free) b &= ~BIT(0);
    // The battle's pause menu: its one choice, escape (how the opening's frogs are left), is no button
    // but a spot the game checks for a touch (BattlePauseButton.IsCheckEscapeScope), centre screen under PAUSE: A taps
    // it. (+ resumes: the game's own "Menu".)
    // BattlePauseButton.IsCheckEscapeScope wants a game button-down AND a touch BEGINNING in the spot on the same frame;
    // one 3-frame tap met that only now and then (4 presses for one escape, 2026-12-04): A now makes 5 taps in 30 frames.
    if (g_battle_paused && !go_live && (pressed & BIT(0)) && !g_tap_left && !g_esc_burst) {
        g_esc_burst = 30;
        LOG("[twewy] battle paused: A taps escape\n");
    }
    if (g_battle_paused) b &= ~BIT(0);
    // The Reaper coin board (EventShinigami: the coin moved slowly to an answer): the d-pad's left / up / right takes the coin to
    // White / the torii / Black - a finger put on the coin and drawn there at a walking pace; down takes it back to the
    // middle. TWEWY_COIN_SPEED: px a frame (default 3). Its screen position: the coin's (ShinigamiCoin.mSpritePosition
    // @0x20) through a fit measured on the box (touch = g * k + o).
    {
        static int drag_t = -1;
        static float fx, fy, gx, gy;
        if (f != g_coin_frame_seen) {
            g_coin_frame_seen = f;
            if (g_coin_live && drag_t < 0) {
                const uint64_t lf = BIT(12) | BIT(16), up = BIT(13) | BIT(17), rt = BIT(14) | BIT(18), dn = BIT(15) | BIT(19);
                int tgt = (pressed & lf) ? 0 : (pressed & up) ? 1 : (pressed & rt) ? 2 : (pressed & dn) ? 3 : -1;
                if (tgt >= 0) {
                    static const float tx[4] = {573, 773, 953, 753}, ty[4] = {493, 287, 500, 440};
                    static int ov = -1;
                    if (ov < 0) ov = getenv("TWEWY_COIN_K") != NULL;
                    float kx = 1.125f, ky = 1.125f, ox = 100.5f, oy = -11;  // (fit: coin 580,400 at 753,440 - 420,447 at 573,493)
                    if (ov) sscanf(getenv("TWEWY_COIN_K"), "%f,%f,%f,%f", &kx, &ky, &ox, &oy);
                    fx = g_coin_x * kx + ox, fy = g_coin_y * ky + oy, gx = tx[tgt], gy = ty[tgt];
                    drag_t = 0;
                    LOG("[twewy] coin: d-pad - drag from %.0f,%.0f (coin %.1f,%.1f) to %.0f,%.0f\n", fx, fy, g_coin_x, g_coin_y, gx, gy);
                }
            }
            if (drag_t >= 0) {
                static float spd = -1;
                if (spd < 0) spd = getenv("TWEWY_COIN_SPEED") ? atof(getenv("TWEWY_COIN_SPEED")) : 3;
                drag_t++;
                if (drag_t > 10) {  // (10 frames on the coin first: the game catches it)
                    float dx = gx - fx, dy = gy - fy, l = sqrtf(dx * dx + dy * dy);
                    if (l > spd) fx += dx / l * spd, fy += dy / l * spd;
                    else fx = gx, fy = gy;
                }
                finger(true, fx, fy);
                if ((fx == gx && fy == gy && drag_t > 10 && ++g_coin_hold > 30) || !g_coin_live || drag_t > 900) {
                    finger(false, 0, 0);
                    LOG("[twewy] coin: put down at %.0f,%.0f (coin %.1f,%.1f)\n", fx, fy, g_coin_x, g_coin_y);
                    drag_t = -1, g_coin_hold = 0;
                }
            }
        }
        if (g_coin_live) b &= ~(BIT(12) | BIT(13) | BIT(14) | BIT(15) | BIT(16) | BIT(17) | BIT(18) | BIT(19));
    }
    // Hachiko's polish (EventHati: rub his stains off, EXIT at the bottom right): a cursor, as the scan's -
    // the left stick (or the d-pad) moves it, the overlay boxes it, A held touches there with a small scrub (a stain needs
    // strokes), a short A press on EXIT taps it. 2026-12-01: the old automatic sweep (A held, the touch wandering over
    // the statue) did not clean his stains, and EXIT could not be chosen at all.
    {
        static int rub_t = -1;
        static bool was_live;
        if (g_hati_live && !was_live) g_hati_x = 815, g_hati_y = 410;  // (each time it opens: the cursor on the statue)
        was_live = g_hati_live;
        if (f != g_hati_frame_seen) {
            g_hati_frame_seen = f;
            if (g_hati_live) {
                float x = g_stick_lx / 32767.0f, y = -g_stick_ly / 32767.0f;
                float mag = sqrtf(x * x + y * y);
                if (mag >= 0.15f) g_hati_x += x * 14, g_hati_y += y * 14;
                if (b & BIT(12)) g_hati_x -= 8;
                if (b & BIT(14)) g_hati_x += 8;
                if (b & BIT(13)) g_hati_y -= 8;
                if (b & BIT(15)) g_hati_y += 8;
                if (g_hati_x < 10) g_hati_x = 10;
                if (g_hati_x > 1270) g_hati_x = 1270;
                if (g_hati_y < 10) g_hati_y = 10;
                if (g_hati_y > 710) g_hati_y = 710;
            }
            if (g_hati_live && (b & BIT(0))) {
                if (rub_t < 0) { rub_t = 0; LOG("[twewy] hati: A down at %.0f,%.0f\n", g_hati_x, g_hati_y); }
                rub_t++;
                // (the first 6 frames still: a press on EXIT is a clean tap; held longer, a small scrub around the cursor)
                float w = rub_t > 6 ? 1.0f : 0.0f;
                finger(true, g_hati_x + w * 22 * sinf(rub_t * 0.7f), g_hati_y + w * 12 * sinf(rub_t * 0.37f));
            } else if (rub_t >= 0) {
                rub_t = -1;
                finger(false, 0, 0);
            }
        }
        if (g_hati_live) b &= ~(BIT(0) | BIT(12) | BIT(13) | BIT(14) | BIT(15) | BIT(16) | BIT(17) | BIT(18) | BIT(19));
    }
    if (kw_live) {  // (the keyword menu: see g_kw_frame)
        const uint64_t up = BIT(13) | BIT(17), down = BIT(15) | BIT(19);
        // (g_kw_cnt stays 0 until the menu has been up once - twewy_keyword_touch clamps it to >=1 - yet kw_live's
        // f - g_kw_frame <= 20 is true for the first 20 presented frames of a run with the menu never shown (g_kw_frame
        // 0): a d-pad press there divided by 0, SIGFPE (BUG-003). No plates up, no wrap.)
        if (pressed & up && g_kw_cnt > 0) g_kw_sel = (g_kw_sel + g_kw_cnt - 1) % g_kw_cnt;
        if (pressed & down && g_kw_cnt > 0) g_kw_sel = (g_kw_sel + 1) % g_kw_cnt;
        if (pressed & (up | down)) LOG("[twewy] keyword menu: plate %d\n", g_kw_sel);
        if (pressed & BIT(0)) g_kw_decide = 1;
        if (pressed & BIT(1)) g_kw_cancel = 1;
        b &= ~(BIT(0) | BIT(1) | up | down);
    }
    if (g_choice_live) {
        const uint64_t up = BIT(13) | BIT(17), down = BIT(15) | BIT(19), side = BIT(12) | BIT(16) | BIT(14) | BIT(18);
        if (g_choice_cnt > 0 && (pressed & (up | down))) {
            g_choice = (g_choice + ((pressed & up) ? g_choice_cnt - 1 : 1)) % g_choice_cnt;
            LOG("[twewy] choice: d-pad %s -> plate %d (buttons %#llx, pressed %#llx)\n", (pressed & up) ? "up" : "down", g_choice,
                (unsigned long long)b, (unsigned long long)pressed);
            g_choice_set = g_choice;
        }
        if (pressed & BIT(0)) g_choice_decide = 1;
        b &= ~(BIT(0) | up | down | side);
    }
    if (g_tut_live && !g_battle_live) {
        uint64_t pr = b & ~0ull;
        (void)pr;
        if ((pressed & BIT(0)) && g_tut_pointer_page) {
            g_tut_advance = 1;
        } else if ((pressed & BIT(0)) && g_tut_has_next && !g_tap_left) {
            TouchPoint p = {(int)g_tut_next[0], (int)g_tut_next[1], 7};
            touch_set(1, &p);
            g_tap_left = 3;
            g_mouse_x = g_tut_next[0], g_mouse_y = g_tut_next[1], g_mouse_until = f + 8;
            LOG("[twewy] tutorial: A taps next / OK\n");
        } else if ((pressed & BIT(1)) && g_tut_has_back && !g_tap_left) {
            TouchPoint p = {(int)g_tut_back[0], (int)g_tut_back[1], 7};
            touch_set(1, &p);
            g_tap_left = 3;
            g_mouse_x = g_tut_back[0], g_mouse_y = g_tut_back[1], g_mouse_until = f + 8;
            LOG("[twewy] tutorial: B taps back\n");
        }
        b &= ~(BIT(0) | BIT(1));
    }
    // Scanning: A touches where the cursor is (a person: their thoughts; a Noise symbol: its battle). The scan takes real
    // touches only once the game has turned to Touch (a finger down turns it, a frame or two late, and the turning touch
    // is lost): two touches - a short one that turns it, a frame off, then the touch that counts (g_scan_tap, per frame).
    // Reading a mind is the game's own: Fire1 with the pointer on the thought (FieldScanFukidasi.Update_Move) - A passes,
    // the cursor is the pointer (twewy_mouse_pos). TWEWY_SCAN_TAP=1: the older way, a touch at the cursor.
    static int scan_tap = -1;
    if (scan_tap < 0) { const char *e = getenv("TWEWY_SCAN_TAP"); scan_tap = e && *e == '1'; }
    if (g_scan && g_scan_detail && (pressed & BIT(1))) {  // B on an open thought: closes it (the game's A - a touch anywhere)
        b = (b & ~BIT(1)) | BIT(0);
        pressed = (pressed & ~BIT(1)) | BIT(0);
    }
    if (g_scan && (pressed & BIT(0))) {
        LOG("[twewy] scan: A at %.0f,%.0f (mode %d)\n", g_cur_x, g_cur_y, g_scan_mode);
        g_scan_dump = 1;
    }
    if (g_scan && g_th_n > 0) {  // L / R: the previous / next thought
        if (pressed & BIT(6)) g_scan_cycle = -1;
        if (pressed & BIT(7)) g_scan_cycle = 1;
        if (pressed & BIT(12)) g_scan_dx = -1, g_scan_dy = 0;  // (d-pad left / up / right / down)
        if (pressed & BIT(13)) g_scan_dx = 0, g_scan_dy = -1;
        if (pressed & BIT(14)) g_scan_dx = 1, g_scan_dy = 0;
        if (pressed & BIT(15)) g_scan_dx = 0, g_scan_dy = 1;
        b &= ~(BIT(6) | BIT(7) | BIT(12) | BIT(13) | BIT(14) | BIT(15) | BIT(16) | BIT(17) | BIT(18) | BIT(19));
    }
    bool on_noise = g_scan && g_scan_lock >= 0 && g_scan_lock < g_th_n && g_th_i[g_scan_lock] < 0 &&
                    (!g_scan_encount || g_enc_armed);  // (a Noise: tapped - in the chain window only one the player moved onto)
    if (g_scan_encount && !on_noise) {  // (the chain window with no Noise picked: A does nothing - 2026-12-09)
        if (pressed & BIT(0)) LOG("[twewy] scan: A in the chain window with no Noise picked - ignored\n");
        b &= ~BIT(0), pressed &= ~BIT(0);
    } else if (scan_tap || on_noise) {
        if (g_scan && (pressed & BIT(0)) && !g_scan_tap) {  // (BUG-004: NOT gated on g_scan_seq - Encount IS the chain window, a Noise tapped now joins the chain; only the talk paths honour the lock)
            g_scan_tap = 1;
            if (on_noise) LOG("[twewy] scan: A taps noise %d at %.0f,%.0f\n", -1 - g_th_i[g_scan_lock], g_cur_x, g_cur_y);
            if (g_scan_encount) g_enc_armed = false;  // (each further chain link is picked again by a move)
        }
        if (g_scan) b &= ~BIT(0);
    }
    g_gate_on = g_battle_live && g_bt.have;
    if (g_battle_live && g_bt.have) {
        if (g_hold) g_hold_btn = (b & g_hold_bit) != 0;  // (a held gesture lasts while its button does)
        if (g_pin_repeat >= 0) g_pin_repeat_held = (b & g_pin_repeat_bit) != 0;
        g_beat_turn = beat_turn_state();
        if (g_beat_turn) {  // (Beat's turn: ZL is his - a command at the foe, beat_finger_frame; the pin buttons and the
                            // left stick stay Neku's)
            if (pressed & BIT(8)) {
                g_beat_cmd_want = true, g_beat_cmd_at = renderer_present_count();
                if (g_beat_turn != 2) LOG("[twewy] beat: ZL - waits for him to finish his attack\n");
            }
            g_beat_cmd_held = (b & BIT(8)) != 0;
            pressed &= ~BIT(8), b &= ~BIT(8);
            g_partner_wait_until = 0;
        } else g_beat_cmd_held = false;
        // One button per pin, left to right as the deck shows them (deck order = BadgeIndex; their icons' x rises
        // with it): the controller's X Y B A - by the LABELS on it, whatever its type (Xbox: left, top, right,
        // bottom) - then L1 and R1 (2026-12-02, as asked). The button makes that pin's own gesture at the
        // target (the game's lock-on, else the nearest enemy), and only that pin may boot from it (twewy_pin_gate);
        // a pin in the other set (Final Remix's Main / Sub) is switched to first - the game's own "X"
        // (BadgeSlotUI.IsPushSlotButton), then the gesture 6 frames on. ZL: the partner's pin, R3 the sync special,
        // ZR the next target.
        uint64_t pin_bit[6];
        static const char *const pin_btn[6] = {"X", "Y", "B", "A", "L1", "R1"};
        pin_buttons(pin_bit);
        // (by SLOT, not by count: button k is deck slot k - BattleBadge.BadgeIndex, whose icon sits at x -682.7 + 160 k - so
        // an empty slot (a deck of slots 0, 1 and 3, Week 2) leaves its button idle instead of moving the later pins
        // down a button; a slot with a pin in each set (Main / Sub) takes the live set's, else switches)
        for (int k = 0; k < 6; k++) {
            if (!(pressed & pin_bit[k])) continue;
            int j = -1;
            for (int i = 0; i < g_ndeck; i++) {
                if (g_deck[i].index != k) continue;
                bool live = !(g_deck[i].slot == 0 || g_deck[i].slot == 1) || (g_deck[i].slot == 0) == g_bt_main_set;
                if (j < 0 || live) j = i;
                if (live) break;
            }
            if (j < 0) { LOG("[twewy] battle: %s - slot %d has no pin\n", pin_btn[k], k + 1); continue; }  // (F6: the other buttons still get their frame)
            const DeckPin *d = &g_deck[j];
            int g = pin_gesture_of(d);
            bool other_set = (d->slot == 0 || d->slot == 1) && (d->slot == 0) != g_bt_main_set;
            // (L1, 2026-12-06: the aim point this press fires at - the foe's class (the enemy log's own read), the aim
            // spot, its distance from Neku - so the press line says what it will hit, not just where. BUG-085: g_bt.tx/ty
            // already carry the lead shift battle_positions applied in place, so this is the AIM point, not the foe's raw
            // logged spot (TWEWY_LOG_ENEMIES / foes@press print the raw ones).)
            char ecl[96] = "";
            if (g_bt.target) {
                uint64_t kl = g_target_obj >= GUEST_LO && g_target_obj < GUEST_HI ? *(uint64_t *)(uintptr_t)g_target_obj : 0;
                uint64_t nm = kl >= GUEST_LO && kl < GUEST_HI ? *(uint64_t *)(uintptr_t)(kl + 0x10) : 0;
                float ed = sqrtf((g_bt.tx - g_bt.nx) * (g_bt.tx - g_bt.nx) + (g_bt.ty - g_bt.ny) * (g_bt.ty - g_bt.ny));
                snprintf(ecl, sizeof ecl, " aim %s @%.0f,%.0f d%.0f", nm >= GUEST_LO && nm < GUEST_HI ? (const char *)(uintptr_t)nm : "?",
                    g_bt.tx, g_bt.ty, ed);
            }
            LOG("[twewy] battle: %s = slot %d, pin %d (psych %d %s): %s%s - Neku %.0f,%.0f target %s %.0f,%.0f%s\n", pin_btn[k], k + 1, j,
                d->psych, badge_class(d->badge), g_gname[g], other_set ? " (switching sets first)" : "", g_bt.nx, g_bt.ny,
                g_bt.target ? "foe" : "none", g_bt.target ? g_bt.tx : 0.0, g_bt.target ? g_bt.ty : 0.0, ecl);
            if (other_set) {
                if (g_pin_pending >= 0) LOG("[twewy] battle: set-switch pending replaced\n");  // (F8: never a silent replace)
                g_slot_switch = 2; g_pin_pending = j; g_pin_pending_t = 6; g_pin_pending_bit = pin_bit[k];
                g_pin_pending_badge = d->badge;  // (BUG-083: fire resolves by badge, not by the slot j it waits in)
                g_pin_pending_at = renderer_present_count();
            } else if (!pins_accepting() || g_gest_n || g_hold || g_drag_rest || g_pq_n || !pr_settled()) {
                // (Neku busy / another pin's gesture running or just made: in line. A held gesture - a drag pin's sweep -
                // runs to its button's release (F5, 2026-12-06: pressing another button no longer cuts it short); a quick
                // one (a slash, a tap: 3-34 frames) is finished)
                if (g_hold) LOG("[twewy] battle: pin %d waits its turn - pin %d's drag is running\n", j, g_press_k);
                int q = 0;
                while (q < g_pq_n && g_pq[q].badge != d->badge) q++;  // (F3: by badge - the deck's slots move under a waiting press)
                if (q == g_pq_n) {
                    if (g_pq_n == PQ_MAX) memmove(&g_pq[0], &g_pq[1], (size_t)(--g_pq_n) * sizeof g_pq[0]), q = g_pq_n;
                    g_pq[q].j = j, g_pq[q].badge = d->badge, g_pq[q].bit = pin_bit[k], g_pq[q].at = renderer_present_count(), g_pq_n++;
                    LOG("[twewy] battle: pin %d waits its turn (%d in line)%s\n", j, g_pq_n, pins_accepting() ? "" : " - Neku can't take a pin now");
                } else g_pq[q].at = renderer_present_count();
                g_pin_wait = g_pq[0].j;
            } else pin_gesture(j, pin_bit[k]);
            continue;  // (F6: a second button pressed the same frame is processed too - the busy check above queues it)
        }
        b &= ~(BIT(0) | BIT(1) | BIT(2) | BIT(3) | BIT(6) | BIT(7) | BIT(8) | BIT(9));
        // (F1, 2026-12-06: ZL / R3 must not hijack a running gesture (BUG-001) - while Neku is busy ZL parks on the
        // partner's own wait path, the icon tap and R3 refuse with a log. The sync value is game-side and does not
        // decay per frame, so refusing R3 loses nothing.)
        bool neku_busy = g_gest_n || g_hold || g_drag_rest || !pr_settled();
        if ((pressed & BIT(8)) && g_partner_pin) {  // ZL: the partner's pin, its own gesture at the target (as X/Y.. do)
            bool free = partner_ready() && !neku_busy;
            LOG("[twewy] battle: ZL = partner pin (psych %d)%s\n", g_deck[PARTNER_K].psych,
                free ? "" : !partner_ready() ? " - she is busy: waits" : " - Neku is busy: waits");
            if (free) pin_gesture(PARTNER_K, BIT(8));
            else g_partner_wait_until = renderer_present_count() + 150;
        } else if ((pressed & BIT(8)) && g_partner_have) {  // (none found: a tap on the partner's icon)
            if (neku_busy) LOG("[twewy] battle: ZL refused - Neku busy\n");
            else {
                float ix = 640 + g_partner_ui[0] * 0.75f, iy = 360 - g_partner_ui[1] * 0.75f;
                GPoint p[2] = {{ix, iy, 3}, {ix, iy, 1}};
                gate_pin(GATE_PARTNER, 45);
                gesture("ZL partner pin", 2, p);
            }
        } else if ((pressed & BIT(5)) && g_special_have && g_special_sync < 1000) {  // (not ready: the game takes a touch
            LOG("[twewy] battle: R3 special not ready (sync %d of 1000)\n", g_special_sync);  // only from 1000 - SpecialBadgeUI.IsCheckTouch;
        } else if ((pressed & BIT(5)) && g_special_have) {  // R3: the sync special      // until then it is parked off screen)
            if (neku_busy) LOG("[twewy] battle: R3 refused - Neku busy (sync %d kept at 1000)\n", g_special_sync);
            else {
                float ix = 640 + g_special_ui[0] * 0.75f, iy = 360 - g_special_ui[1] * 0.75f;
                ui_to_touch(g_special_ui, &ix, &iy);
                GPoint p[2] = {{ix, iy, 3}, {ix, iy, 1}};
                gesture("R3 special", 2, p);
            }
        }
        b &= ~BIT(5);
        if (pressed & BIT(9)) g_target_next = 1;  // (ZR: the next target - L1 is a pin's now)
        if (g_slot_switch > 0) { b |= g_pin_x_bit; g_slot_switch--; }  // (F2: the game's "X" - the X-labeled button's bit)  // (the battle layer's - not the TV pointer's touches)
    }
    if (g_battle_live != g_bt_was_live) { if (!g_battle_live) { g_gest_n = 0; g_hold = HOLD_NONE; finger(false, 0, 0); } g_bt_was_live = g_battle_live; }
    if (cur >= 0) {
        const uint64_t up = BIT(13) | BIT(17), down = BIT(15) | BIT(19), left = BIT(12) | BIT(16), right = BIT(14) | BIT(18);
        int to = cur;
        if (pressed & up) to = nav_move(cur, 0, -1, f);
        else if (pressed & down) to = nav_move(cur, 0, 1, f);
        else if (pressed & left) to = nav_move(cur, -1, 0, f);
        else if (pressed & right) to = nav_move(cur, 1, 0, f);
        if ((pressed & (up | down | left | right)) && getenv("TWEWY_LOG_BOX")) {
            float a[4], z[4];
            touch_rect(&g_buttons[cur], a);
            touch_rect(&g_buttons[to], z);
            LOG("[twewy] nav: %d (%s %.0f,%.0f) -> %d (%s %.0f,%.0f), %d slots\n", cur, g_buttons[cur].rect ? "rect" : "button",
                a[0], a[1], to, g_buttons[to].rect ? "rect" : "button", z[0], z[1], g_nbuttons);
        }
        // The Pins menu: off the stockpile up / left - the open deck slots, the last of them (the nearest: locked ones are
        // no targets, and the nearest the other way was the top bar's settings); from a slot down - or right from the
        // last - the stockpile's first pin
        if (badge_live(f) && (pressed & (up | down | left | right))) {
            bool from_slot = badge_slot(&g_buttons[cur]), from_cell = !from_slot && badge_pickable(&g_buttons[cur]);
            bool to_cell = to != cur && !badge_slot(&g_buttons[to]) && badge_pickable(&g_buttons[to]);
            bool to_slot = to != cur && badge_slot(&g_buttons[to]);
            int pick = -1;
            float bk = -1e30f;
            bool to_bin = to != cur && g_buttons[to].name == g_bin_name;
            if (from_cell && (pressed & (up | left)) && !to_cell && !to_slot && !to_bin) {
                for (int i = 0; i < g_nbuttons; i++)
                    if (badge_slot(&g_buttons[i]) && live(&g_buttons[i], f)) {
                        float q[4];
                        touch_rect(&g_buttons[i], q);
                        if (q[0] > bk) bk = q[0], pick = i;
                    }
            } else if (from_slot && ((pressed & down) || ((pressed & right) && !to_slot && !to_bin))) {
                for (int i = 0; i < g_nbuttons; i++) {
                    if (!live(&g_buttons[i], f) || badge_slot(&g_buttons[i]) || !badge_pickable(&g_buttons[i])) continue;
                    float q[4];
                    touch_rect(&g_buttons[i], q);
                    float k = -(floorf(q[1] / 40) * 4000 + q[0]);
                    if (k > bk) bk = k, pick = i;
                }
            }
            // BUG-007: the d-pad past the stockpile's top / bottom row scrolls it a row while there is more that way
            // (twewy_badge_update runs the game's glide) - the highlight stays on its cell; at the list's ends the
            // move goes on as before (down: the STOCKPILE / MASTERED tabs, up: the deck)
            if (pins_live(f) && from_cell && !to_cell && !g_carry && !g_badge_catch && (pressed & (up | down)) && !(pressed & (left | right))) {  // (not while a pin is carried: up goes to the deck)
                bool dn = (pressed & down) != 0;
                if (dn ? g_badge_top < g_badge_top_max - 1 : g_badge_top > 1) {
                    float hr[4];
                    touch_rect(&g_buttons[cur], hr);
                    g_glide_ax = hr[0] + hr[2] / 2, g_glide_ay = hr[1] + hr[3] / 2, g_glide_hold = true;
                    g_badge_glide_f = f;
                    g_badge_scroll_req = dn ? 1 : -1;
                    to = cur, pick = -1;
                    LOG("[twewy] pins menu: d-pad %s scrolls the list a row (at %.0f, last %.0f)\n", dn ? "down" : "up",
                        g_badge_top, g_badge_top_max);
                }
            }
            if (pick >= 0) to = pick;
        }
        bool moved = to != cur;
        if (to != cur) g_nav_obj = g_buttons[to].obj, cur = to, g_nav_auto = false;
        float r[4];
        touch_rect(&g_buttons[cur], r);
        g_nav_x = r[0] + r[2] / 2, g_nav_y = r[1] + r[3] / 2;
        if (moved && g_glide_hold) g_glide_ax = g_nav_x, g_glide_ay = g_nav_y;  // (BUG-007: moved during a glide)
        bool badge = badge_live(f);
        if (shop_live(f) && !badge) {
            if ((pressed & BIT(1)) && g_carry) { g_carry_back = true, g_carry_auto = false, g_carry = 3, g_carry_settle = 0; pressed &= ~BIT(1); b &= ~BIT(1); }
            if (g_carry) { pressed &= ~(BIT(0) | BIT(1)); b &= ~BIT(1); }
            float q[4];
            touch_rect(&g_buttons[cur], q);
            float qx = q[0] + q[2] / 2, qy = q[1] + q[3] / 2;
            bool item = qx > 660 && qx < 1170 && qy > 440 && qy < 700 && q[2] < 200 && q[3] < 200;
            if ((pressed & BIT(0)) && item && !g_tap_left && g_buttons[cur].obj == g_shop_sel) {  // A again: to the register
                g_carry = 1, g_carry_t = 0, g_carry_back = false, g_carry_auto = true;
                g_carry_x = g_carry_sx = qx, g_carry_y = g_carry_sy = qy;
                g_carry_dx = g_regi_x, g_carry_dy = g_regi_y;
                pressed &= ~BIT(0);
                LOG("[twewy] shop: A carries the item at %.0f,%.0f to the register %.0f,%.0f\n", qx, qy, g_regi_x, g_regi_y);
            } else if ((pressed & BIT(0)) && item) g_shop_sel = g_buttons[cur].obj;  // (the tap below selects it)
        }
        if (badge && (pressed & BIT(1)) && (g_carry == 1 || g_carry == 2)) {  // B while carrying: back
            g_carry_back = true, g_carry = 3, g_carry_settle = 0;
            pressed &= ~BIT(1);
            b &= ~BIT(1);
        }
        if (badge && g_carry) b &= ~BIT(1);
        if (badge && (pressed & BIT(0)) && g_carry == 2) {  // A while carrying: put it down at the highlight
            g_carry = 3, g_carry_settle = 0, g_carry_back = false;
            pressed &= ~BIT(0);
        } else if (badge && (pressed & BIT(0)) && g_carry) {
            pressed &= ~BIT(0);
        } else if (badge && (pressed & BIT(0)) && !g_tap_left && badge_pickable(&g_buttons[cur])) {  // A on a pin: pick up
            g_carry = 1, g_carry_t = 0, g_carry_back = false, g_carry_auto = false;
            g_carry_x = g_carry_sx = g_nav_x, g_carry_y = g_carry_sy = g_nav_y;
            pressed &= ~BIT(0);
        }
        if ((pressed & BIT(0)) && !g_tap_left) {  // A: a tap at the button's centre (3 frames down)
            TouchPoint p = {(int)g_nav_x, (int)g_nav_y, 7};
            touch_set(1, &p);
            g_tap_left = 3;
            LOG("[twewy] menu: tap %.0f,%.0f (button %llx)\n", g_nav_x, g_nav_y, (unsigned long long)g_nav_obj);
        }
        // BUG-007: the stockpile scrolls on the game's JoyUp/JoyDown - the right stick (bits 21/23, input.c fill_state;
        // GetButton answers them since twewy_joy_words) - and the d-pad past its top / bottom row (above). (The d-pad
        // used to set JoyUp/JoyDown on every press here: dead while the words were refused, and once they worked it paged
        // every menu's list at each press while the highlight walked - gone.)
        {   // (instrumentation, once a second while the Pins menu is up and the right stick is tilted: its axes)
            bool rstick = abs(g_stick_rx) > 8192 || abs(g_stick_ry) > 8192;
            if (rstick && pins_live(f)) {
                static uint64_t last_scroll_log;
                if (f - last_scroll_log >= 60) {
                    last_scroll_log = f;
                    LOG("[twewy] pins menu: right stick rx %d ry %d (list at %.0f, last %.0f)\n", g_stick_rx, g_stick_ry,
                        g_badge_top, g_badge_top_max);
                }
            }
        }
        b &= ~(BIT(0) | up | down | left | right);  // (the menu owns them while buttons are on screen)
    }
    pthread_mutex_unlock(&g_button_lock);
    return b;
}
// AppInput.get_mousePosition's result (patches.py: after the pointer read; a Vector3 in s0-s2): while scanning, the scan's
// cursor. Unity's mouse position: pixels from the bottom left - of a 1280x720 screen (checked: the centred pointer
// read 640,360).
TWEWY_HOOK void twewy_mouse_pos(Cpu *c) {
    static int nlog;
    float ox, oy;
    uint32_t bx = (uint32_t)c->v[0], by = (uint32_t)c->v[1];
    memcpy(&ox, &bx, 4), memcpy(&oy, &by, 4);
    if (nlog++ < 3) LOG("[twewy] mouse position %.1f,%.1f%s\n", ox, oy, g_scan ? " (scan: the cursor instead)" : "");
    bool tap = renderer_present_count() < g_mouse_until;
    if (!g_scan && !tap) return;
    float x = tap ? g_mouse_x : g_cur_x, y = 720 - (tap ? g_mouse_y : g_cur_y);
    uint32_t ux, uy;
    memcpy(&ux, &x, 4), memcpy(&uy, &y, 4);
    c->v[0] = ux, c->v[1] = uy;
}
// The highlight for the overlay (runtime/ui/menu.mm): 1 + its rectangle (touch coordinates: left, top, w, h)
static int nav_highlight_(float out[4], const char **why);
// (the overlay asks every frame) TWEWY_LOG_BOX: each change of what is boxed - which kind, where
TWEWY_HOOK int twewy_nav_highlight(float out[4]) {
    const char *why = "button";
    int r = nav_highlight_(out, &why);
    // (no box around a whole panel - an eighth of the screen and more: the Items menu's item area was boxed for a frame as
    // the menu opened, before its icons were up - a yellow flash; the selection is unchanged, only not drawn)
    if (r && out[2] * out[3] >= 1280.0f * 720.0f / 8) r = 0;
    static int on = -1;
    if (on < 0) on = getenv("TWEWY_LOG_BOX") != NULL;
    static int lr = -1;
    static const char *lw;
    static float lo[4];
    if (on && (r != lr || (r && (why != lw || (why && lw && strcmp(why, lw)) || fabsf(out[0] - lo[0]) > 30 || fabsf(out[1] - lo[1]) > 30)))) {
        if (r) LOG("[twewy] box: %s at %.0f,%.0f %.0fx%.0f (frame %llu)\n", why, out[0], out[1], out[2], out[3],
                   (unsigned long long)renderer_present_count());
        else LOG("[twewy] box: none (frame %llu)\n", (unsigned long long)renderer_present_count());
        lr = r, lw = why;
        memcpy(lo, out, sizeof lo);
    }
    return r;
}
static int nav_highlight_(float out[4], const char **why) {
    uint64_t f = renderer_present_count();
    pthread_mutex_lock(&g_button_lock);
    if (g_scan) {  // (the scan's cursor: a small box; on a thought, a box the thought's size)
        *why = "scan";
        out[0] = g_cur_x - 22, out[1] = g_cur_y - 22, out[2] = 44, out[3] = 44;
        if (g_scan_lock >= 0 && g_scan_lock < g_th_n) {
            if (g_th_i[g_scan_lock] < 0) out[0] = g_th_x[g_scan_lock] - 45, out[1] = g_th_y[g_scan_lock] - 45, out[2] = 90, out[3] = 90;
            else out[0] = g_th_x[g_scan_lock] - 110, out[1] = g_th_y[g_scan_lock] - 34, out[2] = 220, out[3] = 68;
        }
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (renderer_present_count() - g_kw_frame <= 20 && g_kw_plates > 0) {  // (the keyword menu's plate the d-pad is on:
        *why = "meme";                                                    // plates 60 high from the top, 640..1150 wide)
        out[0] = g_kw_x > 480 ? 140 : 637, out[1] = (g_kw_top + 60 * g_kw_sel) * 1.125f - 17.5f - 30, out[2] = 510, out[3] = 66;
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (g_choice_live && g_choice_cnt > 0) {  // (the talk's choice the d-pad is on - the game's own tint is too faint,
        *why = "choice";                       // 2026-12-01: EventChoice.S_isTouch takes plates 60 high centred from mTopY,
                                               // x 231..729 game pixels - on screen 387..893 of 1280, measured on Day 2's)
        out[0] = 380, out[1] = (g_choice_top + 60 * g_choice) * 1.125f - 17.5f - 30, out[2] = 520, out[3] = 66;
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (g_hati_live) {  // (Hachiko's polish: the stick-moved cursor)
        *why = "hati";
        out[0] = g_hati_x - 22, out[1] = g_hati_y - 22, out[2] = 44, out[3] = 44;
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (g_tut_live && g_tut_has_next && !g_battle_live) {  // (the tutorial's next / OK icon)
        *why = "tutorial";
        out[0] = g_tut_next[0] - 61, out[1] = g_tut_next[1] - 41, out[2] = 122, out[3] = 82;
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (cards_up(f) && f - g_card_box_frame <= 5) {  // (the fusion card game: the card the d-pad is on)
        *why = "card";
        memcpy(out, g_card_box, sizeof g_card_box);
        pthread_mutex_unlock(&g_button_lock);
        return 1;
    }
    if (f - g_go_frame <= 5 && g_go_obj) {  // (the GAME OVER menu: its cursor's row - CursorID @0xA0, which the d-pad moves -
        // boxed by its own button, Btl_GameOver ..._<row>. The game shows no cursor until a row is touched, and the menu
        // layer's last box stayed on the quit-to-title row whatever row the d-pad was on: 2026-12-04 - it must
        // show which choice is highlighted)
        int cid = *(const int32_t *)(uintptr_t)(g_go_obj + 0xA0);
        char want[16];
        snprintf(want, sizeof want, ")_%d ", cid);
        for (int i = 0; i < g_nbuttons; i++) {
            const TwButton *bt = &g_buttons[i];
            if (!bt->name || f - bt->frame > 5 || !strstr(bt->name, "Btl_GameOver") || !strstr(bt->name, want)) continue;
            touch_rect(bt, out);
            *why = "game over row";
            pthread_mutex_unlock(&g_button_lock);
            return 1;
        }
        pthread_mutex_unlock(&g_button_lock);
        return 0;
    }
    if (g_battle_live && !g_battle_paused) {  // (no box in battle: the target is the nearest foe - 2026-11-29)
        pthread_mutex_unlock(&g_button_lock);
        return 0;
    }
    int cur = -1;
    for (int i = 0; i < g_nbuttons && !g_field_free && !g_battle_live && !tinpin_live(f); i++)
        if (g_buttons[i].obj == g_nav_obj && live(&g_buttons[i], f)) cur = i;
    if (cur >= 0) touch_rect(&g_buttons[cur], out), *why = g_buttons[cur].name ? g_buttons[cur].name : "button";
    pthread_mutex_unlock(&g_button_lock);
    return cur >= 0;
}

// AppInputBehaviour.SetDefaultButtonDict (handheld mode's table), before its last AddDictionary: the game's words
// for continue / skip / back / menu / tab, bound as in its single right Joy-Con table (SetButtonDictJoyConRight,
// 0x7bdcc4), so its own button checks work - S_TalkIsKeySkip's GetButtonDown("Fire1") to continue a comic panel, for one. The
// words are that table's string literals, set up by its method initialiser (flag 0x29ac66d, index via 0x2976e40),
// which runs first if that table never has.
TWEWY_HOOK void twewy_button_dict(Cpu *c) {
    static const struct { uint32_t lit; uint32_t button; const char *name; } words[] = {
        {0x29cca98, 0x1, "Fire1"},   // A
        {0x29ccad8, 0x2, "Skip"},    // B
        {0x29ccb40, 0x2, "Back"},    // B
        {0x29ccb38, 0x400, "Menu"},  // +
        {0x29ccb48, 0x80, "Tab"},    // R
        // the menus' own pad words (UIBadgeLayout, UIShopLayout, UIChapterLayout, BattleResult..: lists scroll and
        // pages turn by them) - only in the Joy-Con tables, on the stick: here the right stick's, as the right
        // Joy-Con's (the d-pad and left stick move the highlight; tools: classwords.py / dictwords.py)
        {0x29ccae0, 1u << 21, "JoyUp"},
        {0x29ccae8, 1u << 23, "JoyDown"},
        {0x29ccaf0, 1u << 20, "JoyLeft"},
        {0x29ccaf8, 1u << 22, "JoyRight"},
    };
    uint64_t dict = c->x[19];
    Cpu saved = *c;
    uint8_t *inited = (uint8_t *)(uintptr_t)(MAIN_BASE + 0x29ac66d);
    if (!*inited) {
        uint64_t idx = *(uint64_t *)(uintptr_t)(MAIN_BASE + 0x2976e40);
        c->x[0] = *(uint32_t *)(uintptr_t)idx;
        guest_call(c, MAIN_BASE + 0xd91e74);
        *inited = 1;
    }
    int added = 0;
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        uint64_t str = *(uint64_t *)(uintptr_t)(MAIN_BASE + words[i].lit);
        if (!str) { LOG("[twewy] button word %s: no string\n", words[i].name); continue; }
        c->x[0] = dict, c->x[1] = str, c->x[2] = words[i].button, c->x[3] = 0;
        guest_call(c, MAIN_BASE + 0x859d04);  // NPadButtonDictionary.AddDictionary(string, NpadButton)
        added++;
    }
    *c = saved;
    LOG("[twewy] handheld button table: %d game button words added (continue = A, skip/back = B, menu = +, tab = R, Joy* = right stick)\n", added);
}

// ---- BUG-007 round-5 (2026-12-07): DIAGNOSTICS ONLY -- the menu-scroll path at runtime. The user's natural-play
// test: the Pins menu is up, the host sets JoyUp/JoyDown (bits 21/23 -- the d-pad fallback and the right stick both
// reach the npad mask), the dict hook registers the words, and the pin list still does not scroll (the d-pad walks
// the highlight and focus leaves the list at its last row; the list itself never moves). These hooks answer, at
// runtime: is the game's scroll check (UIBadgeLayout$$itemlistfunc's GetButton("JoyDown")) called, which
// AppInputBehaviour instance asks for the menu words, and what does the scroll site's GetButton return while the
// bit is set? Every log line is
// behind TWEWY_LOG_SCROLL=1; nothing here changes behaviour unless TWEWY_TEST_FORCE_PHONE=1 (fail closed, literal
// "1" only, like TWEWY_TEST_FORCE_SCAN) arms the test hook that forces FieldPhone$$isTouch's three open gates, so a
// probe run can reach the menu (the probe saves' scripted PLUS never opened it -- 5+ runs, cause unidentified).
extern _Atomic uint64_t g_input_buttons;  // (the mask the host filled for the game this frame: input.c fill_state)

static int tw_scroll_diag(void) {  // (TWEWY_LOG_SCROLL=1: the log switch for every line below)
    static int v = -1;
    if (v < 0) v = getenv("TWEWY_LOG_SCROLL") != NULL;
    return v;
}

static const struct { uint32_t lit; const char *name; } tw_menu_words[] = {  // (the words twewy_button_dict registers)
    {0x29cca98, "Fire1"}, {0x29ccad8, "Skip"}, {0x29ccb40, "Back"}, {0x29ccb38, "Menu"}, {0x29ccb48, "Tab"},
    {0x29ccae0, "JoyUp"}, {0x29ccae8, "JoyDown"}, {0x29ccaf0, "JoyLeft"}, {0x29ccaf8, "JoyRight"},
};
#define TW_NWORDS ((int)(sizeof tw_menu_words / sizeof *tw_menu_words))

static int tw_menu_word(uint64_t w) {  // (a GetButton* call's word object, x1 -> index into tw_menu_words, or -1)
    for (int i = 0; i < TW_NWORDS; i++)
        if (w == *(const uint64_t *)(uintptr_t)(MAIN_BASE + tw_menu_words[i].lit)) return i;
    return -1;
}

TWEWY_HOOK void twewy_gb_lookup(Cpu *c) {  // (AppInputBehaviour$$GetButton entry, tools/patches.py wrap_fn: x0 = the
    if (!tw_scroll_diag()) return;         //  AppInputBehaviour instance, x1 = the word). Logs WHICH instance asks
    int i = tw_menu_word(c->x[1]);         //  for the menu words and the mask at that moment. ROUND-6b FIX: the
    if (i < 0) return;                     //  round-5 version made a nested guest_call to NPadButtonDictionary$$
    uint64_t app = c->x[0];                //  TryGetValue(x0, word, &out) -- but x0 is an AppInputBehaviour, NOT a
    if (app < GUEST_LO || app >= GUEST_HI) return;  //  dictionary: TryGetValue reads [x0+0x10] as its entry
    uint64_t f = renderer_present_count(); //  collection and iterated it -> signal 11 in Collection<object>$$
    static uint64_t last[TW_NWORDS];       //  IList.IndexOf during Setup (r6 crash: backtrace twewy_gb_lookup+160
    if (last[i] && f - last[i] < 60) return;  //  -> guest_call). The nested call is gone; the GetButton RETURN
    last[i] = f;                           //  VALUE evidence comes from tw_scroll_ret at the scroll sites -- the
    LOG("[twewy] scroll diag: GetButton(\"%s\"): app %llx, mask %#llx frame %llu\n", tw_menu_words[i].name,
        (unsigned long long)app, (unsigned long long)g_input_buttons, (unsigned long long)f);
}

static void tw_scroll_ret(const char *which, Cpu *c) {  // (after a scroll-site GetButton call in
    if (!tw_scroll_diag()) return;                      //  UIBadgeLayout$$itemlistfunc: x0 = the answer it got)
    uint64_t f = renderer_present_count();
    static uint64_t last_up, last_down;
    uint64_t *last = which[3] == 'U' ? &last_up : &last_down;  // ("JoyUp" / "JoyDown")
    if (*last && f - *last < 60) return;  // (rate limit)
    *last = f;
    LOG("[twewy] scroll diag: itemlistfunc GetButton(\"%s\") -> %d (mask %#llx, frame %llu)\n", which,
        (int)(c->x[0] & 1), (unsigned long long)g_input_buttons, (unsigned long long)f);
}
TWEWY_HOOK void twewy_scroll_ret_up(Cpu *c) { tw_scroll_ret("JoyUp", c); }
TWEWY_HOOK void twewy_scroll_ret_down(Cpu *c) { tw_scroll_ret("JoyDown", c); }

// ---- BUG-007 FIX (2026-12-07): the menus' lists scroll by the right stick. HnLib.NPadController.GetButton - the HELD
// check the lists' scroll reads (GetButtonDown has no such rule) - answers false for every word but "Fire1" when player
// 0's pad unit is the handheld npad (0x20): the original game's "handheld = touch only" rule. The recomp plays in
// handheld mode, so the menus' Joy-Con stick words were always false and no list scrolled, whatever the host put in the
// npad state (the round-1..6 evidence: words registered, bits 21/23 set, list frozen). tools/patches.py after_call on
// that rule's String.op_Inequality(word, "Fire1"): for JoyUp/JoyDown/JoyLeft/JoyRight (x21 = the word) the host
// answers "equal" (0), so the call takes the normal per-unit path - the handheld table's words (twewy_button_dict: the
// right stick's bits 20-23, synthesized in input.c fill_state) against the filled npad state. Only the menus ask for
// these words (re/keywords.py: UIBadgeLayout/UIButtonLayout/UIShopLayout/UIChapterLayout/UINRepLayout list + detail
// scrolls, selwindow's +/-, BattleResult's belt) - the field and battles never do. TWEWY_JOY_WORDS=0 turns it off.
TWEWY_HOOK void twewy_joy_words(Cpu *c) {
    static int off = -1;
    if (off < 0) {
        const char *e = getenv("TWEWY_JOY_WORDS");
        off = e && e[0] == '0' && e[1] == 0;
    }
    if (off || !(c->x[0] & 1)) return;  // (the word is "Fire1": the rule lets it through already)
    int i = tw_menu_word(c->x[21]);
    if (i < 5) return;  // (tw_menu_words[5..8] = JoyUp, JoyDown, JoyLeft, JoyRight; anything else keeps the rule)
    c->x[0] = 0;
    uint64_t bit = 1ull << (i == 5 ? 21 : i == 6 ? 23 : i == 7 ? 20 : 22);
    if (g_input_buttons & bit) {  // (the stick is held that way: one line a second per word, so a session log shows it)
        uint64_t f = renderer_present_count();
        static uint64_t last[4];
        if (!last[i - 5] || f - last[i - 5] >= 60) {
            last[i - 5] = f;
            LOG("[twewy] menu: right stick %s (GetButton(\"%s\") reaches the pad)\n",
                i == 5 ? "up" : i == 6 ? "down" : i == 7 ? "left" : "right", tw_menu_words[i].name);
        }
    }
}

static int tw_force_phone(void) {  // (TWEWY_TEST_FORCE_PHONE: fail closed, explicit "1" only)
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("TWEWY_TEST_FORCE_PHONE");
        v = e && e[0] == '1' && e[1] == 0;
    }
    return v;
}

TWEWY_HOOK void twewy_phone_touch(Cpu *c) {  // (FieldPhone.isTouch entry: x0 = this; the open gate's lock flag is
    uint64_t o = c->x[0];                    //  +0x40. Test hook: keep it clear so the gate can be reached.)
    if (o < GUEST_LO || o >= GUEST_HI) return;
    if (tw_force_phone()) *(uint8_t *)(uintptr_t)(o + 0x40) = 0;
}

TWEWY_HOOK void twewy_phone_gate(Cpu *c) {  // (after isTouch's CheckItemHave(30088) call: x0 = the save owns the item?)
    if (tw_force_phone() && !(c->x[0] & 1)) c->x[0] = 1;  // (test hook: force the item gate open)
    if (!tw_scroll_diag()) return;
    uint64_t f = renderer_present_count();
    static uint64_t last;
    if (last && f - last < 60) return;  // (rate limit)
    last = f;
    LOG("[twewy] scroll diag: phone gate: CheckItemHave(30088) -> %d (mask %#llx, frame %llu)\n", (int)(c->x[0] & 1),
        (unsigned long long)g_input_buttons, (unsigned long long)f);
}

TWEWY_HOOK void twewy_phone_menu(Cpu *c) {  // (after isTouch's GetButtonDown("Menu") call: x0 = Menu pressed this frame?)
    int r = (int)(c->x[0] & 1);
    uint64_t mask = g_input_buttons;
    static uint64_t prev_plus;
    bool edge = (mask & 0x400) && !(prev_plus & 0x400);  // (the host's PLUS going down)
    prev_plus = mask;
    if (tw_scroll_diag()) {
        uint64_t f = renderer_present_count();
        static uint64_t last;
        if (!last || f - last >= 60) {  // (rate limit)
            last = f;
            LOG("[twewy] scroll diag: phone menu: GetButtonDown(\"Menu\") -> %d (mask %#llx, frame %llu)\n", r,
                (unsigned long long)mask, (unsigned long long)f);
        }
    }
    if (tw_force_phone() && edge) c->x[0] = 1;  // (test hook: the probe's scripted PLUS never opened the menu; answer it here)
}

void twewy_hooks_init(void) {  // (each boot, after dispatch_init: runtime/hle/game.c game_hooks_init)
    int n = 0;
    LOG("[twewy] hooks: Controller Applet answered by the host; %d game hooks\n", n);
}
