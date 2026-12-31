# Multiplayer and online play

In games for two or more players (co-op or versus), all logic works by seat, so the same code serves playing against the computer, local multiplayer and online play.

- Write `netplay` in game.json, with at most 4 modes:

  ```json
  "netplay": {
    "modes": [
      {"id": "coop", "name": {"en": "Co-op", "zh": "<Simplified Chinese>"}, "teams": 1, "team_size": [2, 4], "min_humans": 1},
      {"id": "duel", "name": {"en": "1v1", "zh": "<Simplified Chinese>"}, "teams": 2, "team_size": [1, 1], "min_humans": 1}
    ]
  }
  ```

  `teams` is the number of teams (1 for co-op), `team_size` the smallest and largest number of seats per team (at most 8 in total), and `min_humans` the smallest number of human players; the game's CPU takes the other seats. Names are in English (`en`) and Simplified Chinese (`zh`), at most 10 characters.
- In `game_init`, call `gw_match_info(&m)`. If it returns 1, this is a match: `m.seats` seats, `m.team[s]` is the team (assigned in seat order: the first few are team 0), `m.kind[s]` is `GW_SEAT_HUMAN` / `GW_SEAT_CPU`, and `m.data[s]` is the data this seat brings into the match. If it returns 0, it is a single-player game and the game sets up the seats itself (against the computer, seat 0 is the player).
- Read `gw_seat_held(s)` and `gw_seat_pressed(s)` every frame; the buttons of CPU seats come from the game's own AI. `gw_held()` is always seat 0.
- `m.me` is the local seat and is **for drawing only** (whom the camera follows, whose status is shown). If the logic reads it, the handhelds will compute different results.
- When someone disconnects or leaves, `game_event` receives `GW_EVENT_SEAT_LEFT` (`arg` is the seat). Call `gw_match_info` again: the `kind` is now `GW_SEAT_LEFT`, and the CPU plays on for that seat.
- During a match START belongs to the system (`gw_seat_held` never contains the START bit) and the game doesn't pause; if `m.flags & GW_MATCH_ONLINE`, don't draw "START to pause". Loading finds no save data (`gw_load` returns -1), saving writes nothing to the card, and records and achievements are not accepted. What a player should bring into the match (stages unlocked so far) is written in single player with `gw_seat_data_set(data, len)`, at most 16 bytes.
- At the end of `game_update`, `gw_match_check(&state, sizeof(state))` hands over the state that the logic uses: one struct without pointers, cleared to zero as a whole at the start of the match before it is filled in.
- Change the state that the logic uses only in `game_update`; `game_render` only reads it. In an online match the system often runs UPDATE without RENDER (this handheld predicts and recomputes when it guessed wrong, or catches up after network delays). If RENDER changes logic state, the handhelds will compute different results.
- Create the HD canvases you need (`gw_canvas_hd`) at the start of the match and don't free them during it (`gw_canvas_free`). Reason: when the system goes back a few frames, it does not restore the pixels of HD canvases, and another picture may already be in the freed place.
- As soon as the match is decided (in co-op: the stage is cleared or everybody is out), call `gw_match_end(&r)`. Before that, show the ending for at most 3 seconds and don't wait for anyone to press a button. `r.place[team]` is the rank (from 1, equal for a draw); in co-op also fill in `r.cleared` and `r.score`. Online, the system shows the results, the rematch and the way out. The game doesn't draw its own choices after a match and doesn't go on to the next stage within the same match.
- No screen in a match waits for one particular person: any seat can choose the stage or the tank, and the first press counts. If nobody presses anything for 10 seconds, start with the selected item (moving the cursor restarts the clock). Reason: anyone may leave at any time.
- **Online play starts from your start menu**: put an "Online" item next to modes such as stages and endless (or one item for each online mode). It can be selected when `gw_online()` is `GW_ONLINE_READY`; when selected, call `gw_match_online(mode index)`, and the system takes over with matchmaking and rooms (the game is then asked to exit; after the match the system starts it again and it is back at its start menu). With `GW_ONLINE_UNBOUND` / `GW_ONLINE_OFFLINE` gray the item out and give the reason in a few words ("Link this handheld to play online", "No network"). With `GW_ONLINE_NONE` (G&W, `gw run`, `gw test`) don't show it. The system draws the screens for matchmaking and room codes, not the game.
- In test scripts, `match` starts a match, and `press@1`, `hold@1` and `leave@1` control other seats (see `guide/tests.md`). `gw run --match <mode>` plays a match in a window, with the CPU in the other seats.
- `gw test` also plays every mode by itself (`online/<mode>`): two copies of the game as two different handhelds, random buttons, one of them skipping most RENDER calls, comparing the state given to `gw_match_check`. It must pass before the game can be sent to a handheld or submitted. If it fails, the message says what differed; the usual causes are logic that reads `m.me` and logic state changed in `game_render`.
- After `gw preview`, the player can try online play on their own handheld before the game is listed: with one handheld the CPU takes the free seats, with two linked to the same account they play each other in a room. Other people can join once the game is listed.
