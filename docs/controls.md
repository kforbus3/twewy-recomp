# Controls

TWEWY -Final Remix- was made for a touch screen (handheld) and a Joy-Con pointer (TV). This port plays it with a
gamepad: the runtime turns the gamepad into the touches and pointer moves the game expects (`runtime/hle/twewy.c`).
Button names below are an Xbox-style controller's; the in-game menu (F1, or both sticks pressed in) can switch how
face buttons are read (Controls: Face buttons).

## Field

| Input | Action |
|---|---|
| Left stick | Move Neku. |
| A | Talk / examine (the nearest person or thing); during a scan, A reads the thought or starts the battle with the Noise under the box. |
| Y | With a talk bubble up: talk to your partner. Otherwise: the mission mail. |
| X | Scan. Outside a scan, X answers a talk's pin prompt (imprinting a meme). |
| L / R, d-pad, sticks | During a scan: move the box between thoughts and Noise. |
| START | Phone menu. |

**Chaining Noise.** After A starts a battle with one Noise, there is a short moment to add more Noise to the same
battle: move the box onto another Noise (d-pad, a flick of the stick, or L / R) and press A. The box stays where it was
tapped until you move it, so a single press never pulls in a neighbouring Noise by itself.

## Battle

| Input | Action |
|---|---|
| X, Y, B, A, L1, R1 | Your deck's pins, left to right. Each button fires only its own pin, at the nearest foe; held, a drag or sweep pin keeps going until you let go. An empty deck slot leaves its button idle. |
| Left stick | Move Neku. |
| ZL | Your partner's pin. If Neku is busy it waits a moment and fires then. |
| R3 | The sync special, when the sync gauge is full. |
| ZR | Next target (a pick is kept for 5 seconds). |
| A, on the battle's pause screen | Escape the battle. |

A pin of the other set (Final Remix's main / sub sets) is switched to first, then fires.

**Beat as your partner.** Beat's pin (ZL) gives him a turn of his own: he runs where he is sent and hits the foes he
reaches until his uses are spent. During his turn Neku keeps the left stick and his pins, and Beat has his own controls:

| Input | Action |
|---|---|
| ZL | Send Beat at the nearest foe he can hit (held: again every half second). |
| Right stick | Steer Beat. |

## Menus

| Input | Action |
|---|---|
| d-pad | Move the yellow box. |
| A | Select. |
| B | Back. |
| Right stick | Scroll lists. |
| R | Switch tabs. |

### Pins

| Input | Action |
|---|---|
| d-pad | Walk the stockpile and the deck slots; past the top or bottom visible row the list scrolls. |
| Right stick up / down | Scroll the stockpile a page at a time (held: keeps paging). |
| A | Pick a pin up, then put it down where the box is - on a deck slot to equip it. |
| B | While carrying: put the pin back. |
| Carry onto the bin (top right), A | Sell it. In the game's window, right = OK; right stick left / right = how many. |

## Minigames and special scenes

| Where | Controls |
|---|---|
| Tin Pin Slammer | Left stick aims your pin, let go to launch; d-pad up / right / down = the three specials. |
| Reaper coin board | d-pad moves the coin to an answer. |
| Card games (partner fusion) | d-pad picks a card, A chooses it. |
| Konishi's fight (Week 2, Day 7) | Keep Neku moving with the left stick while ZL sends Beat at her. When Neku holds Rhyme's pin, its button drops Rhyme on the glowing spot that marks Konishi; then send Beat at her. |
| The final boss's partner chances | When the camera pans up to the captured partners and one of them glows, press A / B / X / Y: the pad makes that partner's touch (Shiki: a tap, Beat: a press held half a second, Joshua: a slash upward). A missed chance gives the dragon a tenth of its HP back. |
| The final boss's pin | When the pin glows, A / B / X / Y touches it. |
| Movies | Any button shows SKIP, B skips. |

## Keyboard

Space = A, Shift = B, X = X, Left Ctrl = Y, Q / E = L / R, the arrows = d-pad, WASD = left stick, Tab = START,
Esc = Minus. Every button and key can be rebound in the in-game menu (Controls).
