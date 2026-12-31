# Tests

## Unit tests (tests/*_test.c)

Unit tests call functions of the game directly, so there is no need to reach a situation by pressing buttons. The functions under test can't be `static` and are declared in a header under `src/` (`src/game.h` in the templates).

```c
#include <gw/gw_test.h>
#include "game.h"

GW_TEST(cannot_reverse)            // called turn/cannot_reverse in the report (file name without _test.c / test name)
{
    GW_EXPECT_EQ(turn(DIR_RIGHT, GW_BUTTON_LEFT), -1);
}
```

| Check | Meaning |
|---|---|
| `GW_EXPECT(cond)` | the condition is true |
| `GW_EXPECT_EQ(a, b)`, `_NE` `_LT` `_LE` `_GT` `_GE` | compares integers; a is the actual value, b the expected one |
| `GW_EXPECT_STR_EQ(a, b)` | the strings are equal |
| `GW_EXPECT_MEM_EQ(a, b, n)` | the first n bytes are equal |
| `GW_FAIL("why")` | always fails |

- The test goes on after a failed check. To stop, write `if (!GW_EXPECT(...)) return;`.
- Every test runs in its own process: globals start from their initial values, the save directory is empty, the random seed is 1, and the `gw` function table works (assets, saves, `gw_random`; you can also include `assets.h`). `game_init` is not called; call it in the test if you need it.
- AddressSanitizer is on: a test that reads out of bounds or crashes fails alone, and `log` in the report has the reason.
- If the code for the rules doesn't draw or play sounds, unit tests can set up any situation freely.

## Test scripts (tests/*.test)

One command per line; `#` starts a comment. Every script starts at power-on (after INIT, before frame 0).

```
seed 42              # random seed (default 1); goes at the top
platform rg34xx      # run as on this device (by default from the profile: gnw-zelda for classic, rg34xx for modern;
                     # rg34xx has effect level 2 and a 720x480 screen, with the picture at 2x in the middle); at the top
screen hd            # run with this screen layer (pixel, hd or native; the game must list it in screens; default: the
                     # highest available); at the top
                     # screen native 16:9 runs native on a screen of exactly that canvas (4:3, 3:2 or 16:9)
press start          # press once: held for 1 frame, then released for 1 frame
hold right 10        # hold for 10 frames; several buttons at once: hold a+right 5
wait 30              # run 30 frames without buttons
expect score == 3    # check a value exported with gw_export_int: == != < <= > >=
expect sound jump    # the sound named jump was played during the last press / hold / wait (an effect or music; the name
                     # is the asset name)
expect nosound jump  # it was not played during that time
snapshot title       # compare with tests/golden/title.png pixel by pixel (after at least 1 frame)
restart              # like a power cut: the game starts again from game_init, save data is kept
reopen               # quit normally and start again: GW_EVENT_EXIT_REQUESTED first (the game can save), then game_init
language zh-Hans     # change the system language (it must be in languages in game.json); gw_language() returns it from
                     # then on, also after a restart; for reference images in each language
menu                 # open and close the system menu: GW_EVENT_MENU_CLOSED arrives before the next frame
sleep                # the handheld sleeps and wakes up: GW_EVENT_RESUME arrives before the next frame
powercut             # the power fails in the middle of the next save, then the game restarts (checks that saves survive).
                     # Put it before the step that saves; if the game saves on exit, follow it with reopen
print x y            # write the current exported values to the report (all of them if no name is given)
watch x y            # from here on, write these values to the report every frame; watch alone turns it off
sheet walk 4         # from here on, capture every 4th frame, until sheet alone or the end of the script; combined into
                     # build/test/<script>-walk.png (for looking at animation, nothing is compared)
match duel 2 cpu 1   # start the game again as a match of the netplay mode duel: 2 seats, seat 1 played by the CPU;
                     # data@0 0a01 gives seat 0 its data for the match
press@1 a            # press a button for seat 1 (also hold@1 right 10); without @ it is seat 0
leave@1              # seat 1 leaves from the next frame on: the game receives GW_EVENT_SEAT_LEFT
```

Scripts with a match are also run once with each human seat as the local one; the state passed to `gw_match_check` must be the same. The report contains the result given to `gw_match_end`. A game with `netplay` also gets one test per mode, `online/<mode>`, without a script (see `guide/online.md`).

After a failed `expect` or `snapshot` the script goes on, and the report lists all failures and the output of `print` / `watch` (`values` of each test in `gw test --json`).

Advice: check every event with a sound (jumping, scoring, losing) once with `expect sound`; you can't hear it, so this is the only way to know it is connected. If the game draws differently depending on the effect level, write another script with `platform rg34xx` to `snapshot` the enhanced picture. Cover rules with unit tests and button sequences with scripts, with at least one `expect` for each sequence, and one `snapshot` for each main screen (title, playing, game over). Use a fixed seed to make random results repeatable. To find out in which frame a value changes, follow it with `watch`, then write the `expect` for the frame you saw.
