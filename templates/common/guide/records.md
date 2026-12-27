# Records and achievements

Every game with a score or a time connects to this. The system keeps the personal best of each mode and the unlocked achievements on the card, and sends them to the worldwide ABXYS ranking when online. The game draws a golden line for the player to chase.

- Write `records` in game.json:

  ```json
  "records": {
    "modes": [
      {"id": "classic", "name": {"en": "Classic", "zh": "<Simplified Chinese>"}, "measure": {"en": "Jumps in one run", "zh": "<Simplified Chinese>"},
       "better": "higher", "display": "number", "unit": {"en": "jumps", "zh": "<Simplified Chinese>"}, "max": 9999}
    ],
    "achievements": [
      {"id": "ten", "name": {"en": "Ten in a row", "zh": "<Simplified Chinese>"}, "description": {"en": "Jump 10 times in one run", "zh": "<Simplified Chinese>"}}
    ]
  }
  ```

  - Texts are given in English (`en`) and Simplified Chinese (`zh`).
  - `modes` are the ranked modes, at most 8; the first is the main one. `better` is `higher` or `lower` (for times). `display` is `number` (the number with its `unit`), `time` (the score is a number of frames, shown as 1:02.33, no `unit`) or `grade` (the score is grade index × 65536 + a number; `grades` lists the names of the grades from low to high, ASCII, at most 7 characters each). `max` is the highest score that can be reached; anything above it is refused.
  - If an option changes what is being compared (clearing 40 lines or 20, the strength of the opponent), make two modes. The player's own trade-offs and aids (starting level, showing the ghost) belong to the same mode. Ways to play that don't come down to one number (against the computer, stages, practice, custom rules) are not ranked; use achievements for them.
  - When a change of the rules or the difficulty makes old and new scores impossible to compare, add 1 to the `balance` of that mode (1 if omitted). Its personal best starts over.
  - At most 64 achievements. With `"hidden": true` the name and description are not shown until it is unlocked. Don't change the `id` of modes and achievements after publishing: records are stored by id.
  - For a puzzle a day that is the same all over the world, mark the mode with `"daily": true` (daily run). It has only a ranking for today, the personal best counts only today's, and it can't be used for challenges. At the start use `gw_record_today()` (today's UTC date in days since 1970-01-01) as the seed of the run, for example `gw_rng_seed(&rng, gw_record_today())`. When it is 0 (the G&W does not know the date), don't offer the daily run.
  - When a player sends a challenge from the handheld, they pick one of the platform's 8 lines. `"challenge_lines": [{"en": "Jump with me!", "zh": "<Simplified Chinese>"}]` adds up to 4 more (at most 24 characters each; they can be in the voice of a character of the game).
- Call `gw_record_begin(mode)` (an index into `modes`) when a run starts and `gw_record_submit(mode, score)` once when it ends. If the return value contains `GW_RECORD_NEW_BEST`, it is a new personal best (the results screen of the game celebrates as usual). Don't submit practice runs or runs that were continued after losing.
- `gw_record_lines(mode, lines, 2)` returns the lines of this mode (`gw_record_line`): first the personal best (absent if there is no score yet), and when online one more to chase: the world record (`GW_LINE_WORLD`), or someone who passed the player within the last 24 hours (`GW_LINE_RIVAL`; draw their pixel avatar before the label: `gw_avatar(line.avatar, pix, colors)` gives an 8×8 grid and four colors). The game decides where the line goes (a vertical line for distance, a horizontal one for height), with `color` as the color and `label` as the text (already formatted, ASCII only). When the player passes a line, the game itself celebrates briefly. Getting the lines once at the start of a run is enough. The line to chase is not part of recordings, so the logic must not depend on it.
- When a run ends (submit), the system slides a results bar one line high up from the bottom of the screen (about 30 pixels of 320×240 in the classic profile). It goes away by itself when the player leaves the results screen with a button (directions don't count), after 10 seconds, or when the next run starts; the game does nothing. The game draws its own results screen as usual, but keeps important text and button hints out of that bottom strip. When an achievement is unlocked, a small badge slides down at the top center for 2 seconds.
- Call `gw_unlock(i)` (an index into `achievements`) when an achievement is reached; `gw_unlocked(i)` tells whether it is unlocked. Achievement screens and rewards in the game rely on that; don't keep another copy in the save data.
- Personal bests and achievements are in slot 4 of the save directory and are restored together with recordings, so the logic may use them. They are still there after `reopen` in test scripts.
