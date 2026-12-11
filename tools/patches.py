"""Hand-written replacements for single guest instructions, keyed by guest address (gen.py applies them while lifting).

TWEWY -Final Remix- v1.0.0 (title 0100C1500B82E000, main build-id 2a5408063198b646, main at 0x7000000000).
Each site carries a check of the game's code there (CHECKS, code_check below): gen.py works it out from the player's own
game files and stops on a mismatch (another game version). The checks are hashes: no game code is kept in this file.
"""
import hashlib
import struct

PATCHES = {}
CHECKS = {}
CHECK_WORDS = 8  # the instructions a check covers, from the site on (32 bytes)


def code_check(words, i):
    """The check of the site at instruction index i of a module's code (words: its instruction words): the first 16 hex
    digits of the SHA-256 of the 8 instructions from the site on (fewer at the very end of the code)."""
    w = words[i:i + CHECK_WORDS]
    return hashlib.sha256(struct.pack(f'<{len(w)}I', *w)).hexdigest()[:16]


def patch(addr, check, fn):
    PATCHES[addr] = fn
    CHECKS[addr] = check


# ---------------------------------------------------------------- whole-function replacements (TWEWY)
# Recompiled code calls a known function directly (a C call), so a runtime hle_override only catches calls through a
# pointer (virtual methods, delegates). replace_fn puts `host(c); return;` at the function's first instruction: every
# caller, direct or not, gets the host function (runtime/hle/twewy.c, exported from the app). Names: the IL2CPP dump.
def replace_fn(addr, check, host):
    patch(addr, check, lambda gen, a, h=host: f'{{ extern void {h}(Cpu *); {h}(c); return; }}')


# Joy-Con setup screens, gone (no gyro pointer to calibrate on a gamepad): their check step reports OK at once
replace_fn(0x700029b820, 'd15f3a548f386a9b', 'twewy_gyro_check')     # UIGyroSensorCheckLayout.UpdateGyroCheck
replace_fn(0x70002b93f0, 'dbcb5678f3b6f121', 'twewy_pointer_check')  # UIPointerReset.UpdatePointerCheck
replace_fn(0x70002c03b8, '29813020b0e21c00', 'twewy_reset_pointer_skip')  # UIResetPointer.UpdateStateFadeIn


# wrap_fn: `host(c);` then the function as it was (the first instruction lifted as usual): watch a call, change its
# arguments, or record its object, without replacing it. The first instruction must lift to plain C (not a branch).
def wrap_fn(addr, check, host):
    def emit(gen, a, h=host):
        ins = gen.lift(a)
        if ins.kind != 'op':
            raise SystemExit(f'wrap_fn {h} at {a:x}: first instruction is {ins.kind}, not plain C')
        return f'{{ extern void {h}(Cpu *); {h}(c); }} ' + ins.code
    patch(addr, check, emit)


# The game's on-screen buttons (gamepad menu navigation, runtime/hle/twewy.c): every active SpriteButton runs Update
# each frame (Unity skips inactive ones), so the ones seen this frame are the buttons on screen.
wrap_fn(0x70006ee1e4, 'aa16fbffbf4bd9e8', 'twewy_button_update')  # SpriteButton.Update (x0 = this; mButtonRect @0x38)

# The game's own button words in handheld mode (runtime/hle/twewy.c twewy_button_dict): AppInputBehaviour.
# SetDefaultButtonDict, before its last entry (x19 = the dictionary). Handheld play is touch only, so that table has
# no "Fire1" (continue a comic panel or a talk), "Skip", "Back", "Menu" or "Tab" - the words the single right Joy-Con
# table (SetButtonDictJoyConRight) gives A, B, B, + and R.
wrap_fn(0x70007be6a8, 'd44a5ef2083a859a', 'twewy_button_dict')

# The battle's GAME OVER menu (runtime/hle/twewy.c twewy_gameover_select): BattleGameOver.Func_SelectMenu, each frame it
# waits for a choice (x0 = this; CursorID @0xA0). The d-pad moves the game's own cursor; A (its Fire1) chooses.
wrap_fn(0x7000250090, '0d14bc4b2ed40277', 'twewy_gameover_select')
wrap_fn(0x700043fa8c, '904c62299f5a4020', 'twewy_cardgame_update')  # CardGame.CardGameUpdate (the fusion card game: runtime/hle/twewy.c)

# The field's talk bubbles (runtime/hle/twewy.c twewy_talk_touch_*): FieldPlayer.IsTalkTouch (Neku's "..." - his
# thoughts, the story's next step) and FieldPartner.IsTalkTouch (the partner's), asked by FieldManager.S_isHeroTalk.
# Touched as before, or A while the bubble is up.
# the operation manual's object, each frame (runtime/hle/twewy.c twewy_manual_update): A presses its own buttons
wrap_fn(0x70002b87a8, '5620f28c622e15e1', 'twewy_manual_update')  # UIOperationsManualLayout.Update
# (debug) the strings put on screen (runtime/hle/twewy.c twewy_set_text, TWEWY_LOG_TEXT)
wrap_fn(0x7000d7c0b8, '70af56b0948815f0', 'twewy_set_text')  # UnityEngine.TextMesh.set_text(string)
wrap_fn(0x7000c62a1c, '6fd8dfb559b70a19', 'twewy_set_text')  # UnityEngine.UI.Text.set_text(string)
# the menus' touch rectangles, each frame (runtime/hle/twewy.c twewy_touch_rect)
wrap_fn(0x7000831498, '23bd0d66122cdff4', 'twewy_touch_rect')  # UITouchControl.isClickRect(Rect)
wrap_fn(0x7000830dd4, '23bd0d66122cdff4', 'twewy_touch_rect')  # UITouchControl.isActiveRect(Rect)
# the Pins menu, each frame (runtime/hle/twewy.c twewy_badge_update: its state; the deck slots as targets)
wrap_fn(0x70001fea20, '83fde099636152f8', 'twewy_badge_update')  # UIBadgeLayout.Update
wrap_fn(0x70002e2c24, '9c1007b42d75878f', 'twewy_shop_update')  # UIShopLayout.Update (the shop's state)
wrap_fn(0x70002202a4, '98c1c20e63c6bcdb', 'twewy_items_update')  # UIButtonLayout.Update (the Items menu: threads to slots)
# IL2CPP's field default value lookup (a walk of the whole metadata table each call): a hash (runtime/hle/twewy.c)
replace_fn(0x7000d9130c, '449b4956df230f3f', 'twewy_field_default_value')
replace_fn(0x70003866dc, '11aaf1e72e886f34', 'twewy_talk_touch_player')
replace_fn(0x700037bef8, '2eb1bbe4b112be15', 'twewy_talk_touch_partner')
replace_fn(0x7000e00160, '54f61590a3962bc9', 'twewy_human_touch')  # FieldHuman.S_isTouch: NPCs / things by A (runtime/hle/twewy.c)
replace_fn(0x700011ea54, 'b435373e83494eb3', 'twewy_keyword_touch')  # EventKeyWordMenu.isTouch: memes by pad
# EventKeyWordMenu.S_BadgeTouchWait's call of EventDecide.IsBadgeTouch: A touches the badge (runtime/hle/twewy.c twewy_kw_badge)
# EventManager.S_TalkEnd's call of EventDecide.IsBadgeTouch: X touches the pin offered at a talk's end (imprint)
patch(0x7000172bb0, '35816c571ec1afaa', lambda gen, a: '{ extern void twewy_talkend_badge(Cpu *); c->x[30] = 0x7000172bb4ull; twewy_talkend_badge(c); }')
patch(0x700011f7d8, '9a4d76f33b2fe47a', lambda gen, a: '{ extern void twewy_kw_badge(Cpu *); c->x[30] = 0x700011f7dcull; twewy_kw_badge(c); }')
replace_fn(0x700039a0b8, '12b19593b7eb09a6', 'twewy_talkicon_touch')
# UIJoyConInfo (the button prompts: BACK / RESET / PAGE / TAB ..) hides them while AppInput.ControllDevice isn't Button
# (@0x7d = style != 2). The gamepad layer's A and the Pins menu's carry are touches (a finger down): every A press blinked
# the prompts off and on, and they were gone while a pin was carried (2026-12-01: flashing while assigning pins).
# Their two reads of the style (UpdateOperationMode, Update) are Button: on a gamepad the prompts always show.
patch(0x700029ebf4, 'c84148e5989221f5', lambda gen, a: '{ c->x[0] = 2; c->x[30] = 0x700029ebf8ull; }')
patch(0x700029f238, 'f6f8486707c9a36f', lambda gen, a: '{ c->x[0] = 2; c->x[30] = 0x700029f23cull; }')  # FieldTalkIcon.IsTouchDown(int): the event marks / talk icons by A

# The game's pointer position (runtime/hle/twewy.c twewy_mouse_pos): AppInput.get_mousePosition ends in a tail call to
# the pointer read (0x7000852c44); called here as a normal call, its Vector3 (s0-s2) then passes the host function -
# which moves it to the scan's cursor while scanning (the sticks move it; A reads the mind under it).
patch(0x70007b8d04, 'c707bfd6fc6d0159', lambda gen, a: '{ extern void f_7000852c44(Cpu *); extern void twewy_mouse_pos(Cpu *); '
      'f_7000852c44(c); twewy_mouse_pos(c); return; }')


# One pin per button (runtime/hle/twewy.c twewy_pin_gate): BattleBadge.IsBoot asks IsValidBadge, then the pin's psychic
# whether the touch made its gesture - so a slash boots EVERY slash pin in the deck (2026-12-02: a button fired the
# other slash pin in 197 of 1464 presses). After that call the host clears the answer for any pin but the one whose
# button made the gesture (x19 = the BattleBadge, w0 = IsValidBadge's answer).
# Unity's GPU memory heap (GfxDeviceNVN; one per NVN memory pool, a free list of (offset, size) + an offset -> size map):
# its Free (0x70011f1258) looks the offset up and pushes (offset, it->second) onto the free list BEFORE checking that the
# lookup found anything. An offset that is not allocated puts a free block of garbage size on the list (the word after
# the map's buckets), and later allocations land on live buffers. 2026-12-05 TWEWY battle blackout, caught by the
# runtime's buffer tracker: at a battle start a 921,600-byte buffer (a 640x360 RGBA capture) was placed over the live
# dynamic-geometry ring - index buffers then held other data (sprites as grids, streaks), backgrounds went black. Every
# not-found path of that Free meets at 0x70011f12b0 (it = end): there the host logs the call (runtime/hle/twewy.c, with
# the size the original would have freed and the callers) and the Free returns as one that found nothing must.
patch(0x70011f12b0, '0fd339f6dd3d3234',
      lambda gen, a: '{ extern void twewy_unity_heap_badfree(Cpu *); twewy_unity_heap_badfree(c); } goto L_70011f133c;')


def after_call(addr, check, target, host):
    patch(addr, check, lambda gen, a, t=target, h=host: (
        f'{{ extern void f_{t:x}(Cpu *); extern void {h}(Cpu *); c->x[30] = 0x{a + 4:x}ull; f_{t:x}(c); {h}(c); }}'))


after_call(0x7000535378, '724346e78906a8bb', 0x70005354e4, 'twewy_pin_gate')  # BattleBadge.IsBoot: the call of IsValidBadge

# Tin Pin Slammer's specials (2026-12-05 audit: stuck in Tin Pin, every touch-only spot checked): TSK_Badge.S_FuncMain
# asks GetButtonDown("Meteor" / "Hammer" / "Needle") for its three specials - words only the Joy-Con
# tables bind (Needle not even those), none in the handheld table the gamepad plays in. After each call the host answers
# for the player's pin (x19 = the TSK_Badge, is_my @0xED) from the d-pad (runtime/hle/twewy.c twewy_tinpin_*).
after_call(0x70007f56e4, '943aeba3baf693c9', 0x70007b96e0, 'twewy_tinpin_meteor')  # the call of AppInput.GetButtonDown("Meteor")
after_call(0x70007f5708, 'c954753201422f4b', 0x70007b96e0, 'twewy_tinpin_hammer')  # the call of AppInput.GetButtonDown("Hammer")
after_call(0x70007f572c, '3df1a608282f9724', 0x70007b96e0, 'twewy_tinpin_needle')  # the call of AppInput.GetButtonDown("Needle")

# Beat's turn (runtime/hle/twewy.c beat_finger_frame): PsychicsBeat.Func_Move takes any push / drag as where he runs -
# Neku's walk and his pins' gestures too. After its call of BattleTouch.get_TouchCommand the host hides the touches that
# aren't Beat's (twewy_beat_touch: the command reads 0), so the left stick walks Neku while ZL / the right stick direct Beat.
after_call(0x7000561020, '13cd569de5072655', 0x70003b2a8c, 'twewy_beat_touch')  # PsychicsBeat.Func_Move: the call of BattleTouch.get_TouchCommand

# The final boss's pin (BOSS06: Boss06BadgeEffect.effect_main asks IsCheckTouchBadge each frame - a touch, or the Joy-Con
# pointer's click, within 129 of the glowing pin): a gamepad makes neither. After the call the host says yes on a face
# button press while it waits (runtime/hle/twewy.c twewy_final_pin).
after_call(0x7000524880, '0708248a463eee06', 0x700052462c, 'twewy_final_pin')  # Boss06BadgeEffect.effect_main: the call of IsCheckTouchBadge

# The final boss's partner chances (Draco Cantus: BattleFieldDragon.TouchCheck, each frame of a chance - at three of its
# HP marks the camera pans up to the captured partners and one glows; it waits for that partner's touch anywhere on the
# screen: Shiki's a tap (command 2), Beat's a press held half a second (6 / 5), Joshua's a slash (4) upward. Missed, the
# dragon gets a tenth of its HP back). A gamepad makes none of them: after the calls the host makes the glowing partner's
# from A / B / X / Y (runtime/hle/twewy.c twewy_chance_*).
wrap_fn(0x7000240cdc, '7daab40efeacdb7c', 'twewy_chance_check')  # BattleFieldDragon.TouchCheck (x0 = this; TargetPartnerID @0xC8)
after_call(0x7000240d40, '1b4f9d3dec9f915a', 0x70003b2a8c, 'twewy_chance_tap')  # Shiki's: the call of BattleTouch.get_TouchCommand
after_call(0x7000240d58, 'e47f7472ac8832e8', 0x70003b2a8c, 'twewy_chance_hold')  # Beat's: the first call of get_TouchCommand
after_call(0x7000240db4, '5ce37c5f0f13a901', 0x70003b2a8c, 'twewy_chance_slash')  # Joshua's: the call of get_TouchCommand
after_call(0x7000240dd8, '8e55b1c9b937f911', 0x7000568140, 'twewy_chance_slash_dir')  # Joshua's: the call of PsychicUtility.IsSlashDir

# Movies' SKIP (MovieSkip): handheld, a touch shows the SKIP button and a touch on it skips - nothing a pad makes. After its
# get_IsHandheldMode calls the host answers no: the TV mode's way - any button shows SKIP (its glyph drawn), B skips.
after_call(0x7000c75fa8, '13921d9650e2b713', 0x70007b81d8, 'twewy_movie_tv')  # MovieSkip.ChechShowButton
after_call(0x7000c76154, '7e5f06aca8c10027', 0x70007b81d8, 'twewy_movie_tv')  # MovieSkip.CheckSkip
after_call(0x7000c76238, 'a425fe97fcfe1083', 0x70007b81d8, 'twewy_movie_tv')  # MovieSkip.Draw (the glyph)

# The mission mail (FieldEventMail.S_isEventMail): with a controller it opens on GetButtonDown("Mission") - a word none of
# the game's button tables binds (TV mode included). After the call the host answers from Y in the field.
after_call(0x7000dfb7cc, '4793312bc10ceb0a', 0x70007b96e0, 'twewy_mail_button')  # the call of AppInput.GetButtonDown("Mission")

# ---- BUG-007 round-5 DIAGNOSTICS (2026-12-07) -- the menu-scroll path at runtime; see runtime/hle/twewy.c's
# round-5 block. TWEWY_LOG_SCROLL=1 arms every log line; TWEWY_TEST_FORCE_PHONE=1 (fail closed, "1" only) arms the
# test hook that forces the phone's open gates so a probe can reach the menu. Neither changes normal play.
# AppInputBehaviour.GetButton entry (x0 = the dictionary the call uses, x1 = the word): does the menu's dictionary
# resolve JoyUp/JoyDown/Menu/..., and what does the host's npad mask hold right then?
wrap_fn(0x70007b9600, 'a187a4f43c7ec844', 'twewy_gb_lookup')
# UIBadgeLayout$$itemlistfunc's two scroll checks (the Pins list): GetButton("JoyUp") / GetButton("JoyDown");
# after each call, log the answer while the mask is known.
after_call(0x70001e899c, '113d8d44381880b4', 0x70007b9544, 'twewy_scroll_ret_up')    # the call of AppInput.GetButton("JoyUp")
after_call(0x70001e89dc, '06a86ee1da108af3', 0x70007b9544, 'twewy_scroll_ret_down')  # the call of AppInput.GetButton("JoyDown")
# FieldPhone$$isTouch's three menu-open gates (the phone the PLUS opens): CheckItemHave(30088), the +0x40 lock,
# GetButtonDown("Menu"). Logged; with the test hook, forced open.
wrap_fn(0x7000382df8, 'b92a1f9bf3020cbc', 'twewy_phone_touch')   # FieldPhone.isTouch entry (x0 = this; clears the lock)
after_call(0x7000382e6c, 'f4ca088d21ca1f2e', 0x700079d3bc, 'twewy_phone_gate')  # the call of ParameterUtility.CheckItemHave(0, 30088, 1, 0, 0)
after_call(0x7000382eb4, 'a867a58ac33c7737', 0x70007b96e0, 'twewy_phone_menu')  # the call of AppInput.GetButtonDown("Menu")

# ---- BUG-007 FIX (2026-12-07): the menus' list scroll. HnLib.NPadController.GetButton (the HELD check; GetButtonDown has
# no such rule) answers false for every word but "Fire1" when player 0's pad unit is the handheld npad (id 0x20) - the
# original game's "handheld = touch" rule. The recomp plays in handheld mode, so the menus' Joy-Con stick words
# (GetButton("JoyUp"/"JoyDown"/"JoyLeft"/"JoyRight"): the Pins/Items/Shop/Chapter/Noise-report lists and Battle Results
# - nothing else asks for them) were always false and no list ever scrolled. After the rule's String.op_Inequality(word,
# "Fire1") the host answers "equal" for those four words (x21 = the word), so they take the normal per-unit path: the
# handheld table's words (twewy_button_dict: right stick) against the filled npad state (runtime/hle/twewy.c
# twewy_joy_words).
after_call(0x700085b930, '68b0e1accf61ce54', 0x7000b57de8, 'twewy_joy_words')  # NPadController.GetButton: the call of op_Inequality(word, "Fire1")
