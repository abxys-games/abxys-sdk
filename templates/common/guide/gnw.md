# Supporting the G&W

Start the game in hd with a modern look (see `guide/screens.md`), and don't lower what modern handhelds show for the sake of the G&W. If the gameplay is simple, the game works without hd graphics and it fits into memory, suggest a G&W version to the player once the game is done. A modern-profile game can also support the modded G&W: add `armv7em-dp` to `targets` in game.json. The G&W runs it in the classic profile: width 320 (`gw_width()`), effect level 1, RGB565. `gw pack` then makes a separate G&W package, `build/<name>@gnw-zelda.gwp` (code and assets for the G&W); the general package does not contain them. Conditions:

- Code, data and heap must also fit into the G&W's {{GNW_GAME_RAM_KB}}KB game area. If modern handhelds need a large heap, give the G&W version a smaller one: `"memory": {"heap": "8M", "stack": "16K", "gnw_heap": "400K"}`; `gw` checks, runs and packs the G&W version with it. Allocate large effect canvases only if `gw_effects() >= GW_EFFECTS_ENHANCED`, and close large images that are used once.
- List only buttons that the G&W has in `buttons`. X, Y, L1 and R1 can only be extra shortcuts: use them if `gw->sys->buttons_available()` reports them, and make sure the game can be played without them.
- The draw cost of every frame stays within the G&W budget of {{GNW_DRAW_BUDGET}}. {{GNW_DRAW_COSTS}}.

Installing it on the G&W: ask the player to put the G&W's card into the computer, identify it with `gw cards`, ask the player, then run `gw preview --card <number>`. It copies the G&W version (see `guide/handheld.md`).

`gw validate` checks against the budgets of both devices. `gw test` runs every script a second time as on the G&W; the exported state must be the same and the draw cost must stay within the budget. Scripts that press X, Y, L1 or R1 are not run again for the G&W, so every rule needs at least one script that uses only the G&W's buttons. `gw run --platform gnw-zelda` shows the picture on the G&W. If the G&W draws something differently (hard-edged lighting, for example), write another script that starts with `platform gnw-zelda` and takes a `snapshot` of it.
