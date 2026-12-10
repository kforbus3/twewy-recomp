# Changelog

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
