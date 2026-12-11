# Changelog

## Unreleased

- Beat's turn: Neku keeps the left stick and his pins while Beat is out; ZL sends Beat at the nearest foe he can hit and
  the right stick steers him. The game took Neku's walk as orders for Beat too (any press or drag); now Beat follows
  only the touches made for him.
- Konishi's fight (Week 2, Day 7): Rhyme's pin is aimed at the glowing spot that marks her.
- The final boss (Week 3, Day 7): its partner chances. When the camera pans up to the captured partners, A / B / X / Y
  makes the glowing partner's touch (Shiki's tap, Beat's held press, Joshua's upward slash). A gamepad couldn't make
  any of them, so every chance was missed and the dragon got a tenth of its HP back each time.

## v0.1.0 - first public source (unreleased)

- *The World Ends with You -Final Remix-* v1.0.0 recompiled from the player's own game files; tested on Linux x86-64
  (AMD Radeon, Vulkan) at 1080p / 60 fps, through Week 1 and into Week 2.
- Gamepad controls for a touch-screen game: battles (one button per pin, held = keeps using it, nearest-foe targeting,
  next target, the partner's pin, the sync special), the scan (thoughts, Noise, chains: move the box to chain another
  Noise), talks, choices, memes, imprinting, the Pins / Items / shop menus with list scrolling and selling, the Reaper
  coin board, Tin Pin Slammer, the final boss's pin, the mission mail and movie skipping.
- Renderer fixes found with TWEWY: large textures get the periodic re-hash too, D24S8 depth emulated without breaking
  UI depth ties on AMD, and a guard for Unity's GPU heap freeing an offset it never allocated.
- Nothing of the game in the repository: patch places are checked by hashes of the game code, the romfs by hashes of
  its file paths and sizes.
- Everything inherited from upstream for other games, online services and other platforms removed: their hooks,
  settings, data and renderer tuning, online play and its server, Discord status, the self-updater, the start screen
  and its setup (the game starts straight in; missing files are reported), and the Windows / macOS / Android builds.
  The program reports TWEWY's own program id and offers TWEWY's text languages.
