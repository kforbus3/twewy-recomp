// User settings (bros35.ini in the data folder), edited from the in-game menu.
#pragma once
#include <stdbool.h>
#include <stddef.h>

// The player's name (Settings.player_name): at most as many characters as a Switch nickname, 10
#define PLAYER_NAME_MAX 10
enum { RES_MATCH = 0, /* 1..8: older files' 1x..8x, now RES_FIXED */ RES_DYNAMIC = 9, RES_Q75 = 10, RES_Q25 = 11, RES_Q50 = 12,
       RES_FIXED = 13 /* g_settings.res_lines lines */ };
// (11 was 67% of the display: "67%" in the settings file now loads as RES_Q75)
// The fixed render heights the Video tab offers (lines; 900 = the Switch's docked image) and their names
enum { N_RES_LINES = 5 };
extern const int g_res_lines[N_RES_LINES];
extern const char *const g_res_names[N_RES_LINES];
// AMD FSR 3 / FSR 4 (runtime/nvn/fsr.h): temporal, where AMD's runtime runs them (else FSR 4
// -> FSR 3 -> FSR 1); FSR 1 also scales the frames they can't take (menus, movies)
enum { UPSCALE_BILINEAR = 0, UPSCALE_FSR1 = 2 /* AMD FSR 1 */, UPSCALE_FSR3 = 3, UPSCALE_FSR4 = 4 };
enum { AA_OFF = 0, AA_SMAA = 1 };
// Face buttons (runtime/input_bind.h): Labels = menus by the controller's labels (A confirms on any controller), play
// by the bindings (by position); Nintendo = by position everywhere, as on a Switch; Xbox = A at the bottom everywhere
// (the bindings swapped: runtime/hle/bindings.c)
enum { FACE_LABELS = 0, FACE_NINTENDO = 1, FACE_XBOX = 2, FACE_COUNT };
// Audio tab "Speakers" (runtime/services/audio.c out_channels): the game's 5.1 mix as the output device takes it
// (Auto), folded to stereo, as it is, or spread over 7.1
enum { SPEAKERS_AUTO = 0, SPEAKERS_STEREO = 1, SPEAKERS_51 = 2, SPEAKERS_71 = 3, SPEAKERS_COUNT };
enum { HDR_PEAK_MIN = 400, HDR_PEAK_MAX = 4000, HDR_PAPER_MIN = 80, HDR_PAPER_MAX = 500 };  // (nits: Video tab "HDR")
enum { HDR_WIDE_MAX = 100 };  // (percent: Video tab "Wide color")
enum { HDR_HUD_MIN = 10, HDR_HUD_MAX = 200 };  // (percent of paper white: Video tab "HUD brightness")
#define DEADZONE_MAX 0.30f  // (a stick's dead zone, 0..this: Controls tab)
#define STRAIGHT_MAX 20     // (the left stick's straight-ahead snap, degrees: Controls tab)
#define RUMBLE_STRENGTH_MAX 2.0f  // (rumble strength, 0..this = 200%: Audio tab)
// System language served to the game (runtime/services/am.c GetDesiredLanguage, services/hid_set.c GetLanguageCode):
// the game picks its text language from it, as it would from the Switch's own system setting. LANG_AUTO follows the
// host locale ($LC_ALL / $LC_MESSAGES / $LANG); the rest are the codes of the languages the game has text for.
enum { LANG_AUTO = 0, N_LANGUAGES = 9 };  // (an ini's language not among them - an older version's "ru" - is Auto)
extern const char *const g_language_codes[N_LANGUAGES];  // what the game is told: "ja", "en-US", "es", ...
extern const char *const g_language_names[N_LANGUAGES];  // for the menu ("Auto", "Japanese", ..., "Spanish")

typedef struct {
    bool fullscreen;
    int res_mode;        // RES_MATCH, RES_FIXED (res_lines), RES_DYNAMIC, RES_Q75/50/25 (share of the display)
    int res_lines;       // RES_FIXED: render height in lines, one of g_res_lines (2160 = 4K)
    int upscaler;        // UPSCALE_*: how a lower internal resolution reaches the window (AMD FSR 1, 3 or 4)
    bool dlss;           // NVIDIA DLSS in place of the upscaler and anti-aliasing where it runs (runtime/nvn/dlss.h);
                         // elsewhere, or when it can't, the upscaler and anti-aliasing above
    int antialias;       // AA_*: anti-aliasing of the game image before it is scaled to the window
    int aniso;           // texture filtering: anisotropic level forced on the game's mipmapped samplers (2..16), 0 =
                         // the game's own (runtime/nvn/vulkan/textures.c vk_sampler)
    float volume;        // master volume, 1 = 100%
    bool reverb;         // room reverb effect
    int speakers;        // SPEAKERS_*: the output's channels (runtime/services/audio.c), applied live
    bool rumble;         // controller rumble (runtime/hle/rumble.c)
    float rumble_strength;  // rumble: 1 = 100%, 0..RUMBLE_STRENGTH_MAX (rumble.c)
    bool hd_rumble;      // HD rumble: the game's own vibration on a Switch Pro Controller / Joy-Con, a wired DualSense's
                         // haptics (rumble.c); off: the plain two motors on every controller
    float deadzone[2];   // the left / right stick's dead zone, a share of full tilt (0..DEADZONE_MAX): runtime/hle/input.c
    int straight_deg;    // the left stick within this many degrees of straight up or down reads straight (0..STRAIGHT_MAX;
                         // 0 off; kept off: settings.c fixed_options)
    bool movie_audio;
    bool show_fps;
    bool vsync;          // no tearing (runtime/nvn/vulkan/device.c present_mode)
    bool preload_shaders;  // every shader recorded so far is built as the game starts (runtime/nvn/vulkan/exec.c
                           // vk_preload_start): nothing seen before pops in when it's first drawn in a session
    bool texture_mods;   // the game's textures replaced by the files in mods/ (runtime/nvn/vulkan/texmods.c), from start
    bool dump_textures;  // each texture the game loads written to dump/textures/, named for mods/ (texmods.c)
    char mods_order[2048];     // emulator mods (runtime/mods.c): their folder names, highest priority first, '|' between
    char mods_disabled[2048];  // ... and those switched off, '|' between (a mod in neither: on, below the ordered ones)
    bool hdr;            // HDR output when the display takes it (runtime/nvn/vulkan/hdr.c): the game's highlights
                         // past paper white, up to hdr_peak
    int hdr_peak;        // HDR: the display's peak brightness, nits (HDR_PEAK_MIN..MAX)
    int hdr_paper;       // HDR: paper white - the menus, the HUD, a white wall in daylight - nits (HDR_PAPER_MIN..MAX)
    int hdr_wide;        // HDR: Wide color, percent (0..HDR_WIDE_MAX; 0 = the game's colors): the scene's colors pushed
                         // past BT.709, up to BT.2020 (runtime/nvn/vulkan/hdr.c pr_widen)
    int hdr_hud;         // HDR: HUD brightness, percent of paper white (HDR_HUD_MIN..MAX; 100 = paper white): the HUD,
                         // menus next to the world, which keeps its brightness (hdr.c vk_hdr_ui_nits, #92)
    bool gyro;           // the controller's gyro / accelerometer reach the game's motion sensor (runtime/hle/motion.c; kept
                         // off: settings.c fixed_options)
    bool steam_controller_direct;  // (settings file only) SDL's own Steam Controller driver, for its gyro without
                                   // Steam Input (the window code sets SDL_HINT_JOYSTICK_HIDAPI_STEAM)
    int language;        // LANG_AUTO or an index into g_language_codes: the game's text language
    int face_buttons;    // FACE_*: what A / B / X / Y are in menus and in play (set through bind_set_face_buttons: it
                         // swaps the bindings going to or from Xbox)
    char player_name[40];  // the profile's nickname the game shows (runtime/services/acc.c): up to PLAYER_NAME_MAX
                           // characters, UTF-8; "Player" by default
} Settings;

extern Settings g_settings;

void settings_load(void);
void settings_save(void);
// A typed name made fit: control characters out, spaces trimmed, cut after PLAYER_NAME_MAX characters (a whole UTF-8
// character at a time); empty becomes "Player"
void settings_fix_player_name(char *name, size_t cap);
// Running on a Steam Deck (Linux: Steam's SteamDeck=1, or Valve's Jupiter / Galileo board)
bool settings_on_steam_deck(void);
// The Video tab's Steam Deck presets (also a Deck's first start, with no settings file yet): 30 = a steady 30 fps at
// the screen's resolution, 60 = 60 fps from 75% of it with FSR 1
// The language code to serve the game ("es", "en-US", ...): the setting, or the host locale for LANG_AUTO
const char *settings_language(void);
// That code's name for the menu ("Spanish")
const char *settings_language_name(void);
