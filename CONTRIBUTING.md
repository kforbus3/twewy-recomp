# Contributing

Bug reports, testing on other hardware and code contributions are all welcome.

## The one hard rule: nothing of the game

Nothing taken from the game may ever be committed, or attached to an issue or pull request:

- no copies of the game in any form, no extracted game files (`extracted/`), no generated code (`generated/`), no game
  library (`bros35game.*`), no Il2CppDumper output (`dump/`)
- no game assets of any kind: textures, models, music, movies, text, data files - also not "just one file for testing"
- no instruction bytes of the game: a patch in `tools/patches.py` carries a hash of the code at its place
  (`code_check`, worked out from your own game files), never the code itself; no disassembly listings in comments
- no game text (dialogue, menu text) quoted in code or comments: describe what it does instead

Addresses, object offsets and the names of the game's classes and methods are fine: they are how a patch finds its
place. Screenshots and short clips in bug reports are fine too.

## Reporting a problem

- what happened, what you were doing and where in the game, and your system (distribution, CPU, GPU and driver)
- `bros35.log` from the data folder (replaced at every start: copy it before starting again), and if you can, a copy
  of your `save` folder
- how to make it happen again, if you know

## Code

- Build cleanly (`make -j`), and say what you tested and on which GPU.
- Keep to the existing style: comments say why, with the date and what was seen when a fix came from a report.
