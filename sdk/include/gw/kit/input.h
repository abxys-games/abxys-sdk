/* Kit, input: auto-repeat, how long a button is held, button buffering and directions, built on gw_held / gw_pressed.
 * The SDK updates the state once per frame before game_update, so the game just calls these functions. The logic only
 * counts frames, so a replay gives the same results.
 * A unit test has no frame loop: feed the buttons with gw_input_feed first. */
#ifndef GW_KIT_INPUT_H
#define GW_KIT_INPUT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* How many frames in a row button (a single GW_BUTTON_*) has been held: 1 in the frame where it goes down, 0 if it is
 * not held. */
uint32_t gw_held_frames(uint32_t button);
/* Auto-repeat: counts once in the frame where a button goes down, then, after it has been held for delay frames, once
 * more every "every" frames (no repeat if every is 0).
 * Returns the mask of the buttons that count in this frame. Menu cursor: gw_repeat(20, 6) & GW_BUTTON_DOWN. */
uint32_t gw_repeat(uint32_t delay, uint32_t every);
/* Button buffering: if button went down in this frame or at most window frames ago and has not been taken yet, takes it
 * and returns 1; otherwise returns 0.
 * A jump pressed a few frames before landing: if (on_ground && gw_buffered(GW_BUTTON_A, 6)) jump(); */
int gw_buffered(uint32_t button, uint32_t window);
/* Direction of the D-pad: -1, 0 or 1 (right and down are 1); two opposite directions held together give 0. */
int32_t gw_axis_x(void);
int32_t gw_axis_y(void);

/* Advance the state above by one frame, with held as the buttons held in this frame. The SDK calls it every frame (with
 * gw_held()); a game only calls it itself in unit tests, or to use another source of input (a recording, virtual
 * buttons of an AI). */
void gw_input_feed(uint32_t held);
/* Clear all state (use it when changing screens, so that a button held on the previous screen does not repeat on the
 * new one). */
void gw_input_reset(void);

GW_EXTERN_C_END

#endif
