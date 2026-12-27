/* Kit: input (see gw/kit/input.h). */
#include "gw/gw.h"

#define BUTTONS 14 /* bits 0 to 13 of GW_BUTTON_*, up to GW_BUTTON_R2 */
#define NEVER   0xFFFFu

static uint16_t held_frames[BUTTONS]; /* how many frames in a row the button has been held, at most 0xFFFE */
static uint16_t since_press[BUTTONS]; /* frames since the last press that has not been taken;
                                       * NEVER means there is none */
static uint32_t held_now;
static uint8_t started;

void gw_input_reset(void)
{
    for (uint32_t i = 0; i < BUTTONS; i++) {
        held_frames[i] = 0;
        since_press[i] = NEVER;
    }
    held_now = 0;
    started = 1;
}

void gw_input_feed(uint32_t held)
{
    if (!started) {
        gw_input_reset();
    }
    for (uint32_t i = 0; i < BUTTONS; i++) {
        if (since_press[i] < NEVER - 1u) {
            since_press[i]++;
        }
        if (held & (1u << i)) {
            if (held_frames[i] == 0) {
                since_press[i] = 0;
            }
            if (held_frames[i] < 0xFFFEu) {
                held_frames[i]++;
            }
        } else {
            held_frames[i] = 0;
        }
    }
    held_now = held;
}

static uint32_t index_of(uint32_t button)
{
    for (uint32_t i = 0; i < BUTTONS; i++) {
        if (button == (1u << i)) {
            return i;
        }
    }
    return BUTTONS;
}

uint32_t gw_held_frames(uint32_t button)
{
    uint32_t i = index_of(button);
    return i < BUTTONS ? held_frames[i] : 0;
}

uint32_t gw_repeat(uint32_t delay, uint32_t every)
{
    uint32_t out = 0;
    for (uint32_t i = 0; i < BUTTONS; i++) {
        uint32_t n = held_frames[i];
        if (n == 1 || (every != 0 && n > delay && (n - 1u - delay) % every == 0)) {
            out |= 1u << i;
        }
    }
    return out;
}

int gw_buffered(uint32_t button, uint32_t window)
{
    uint32_t i = index_of(button);
    if (i == BUTTONS || since_press[i] == NEVER || since_press[i] > window) {
        return 0;
    }
    since_press[i] = NEVER;
    return 1;
}

int32_t gw_axis_x(void)
{
    return ((held_now & GW_BUTTON_RIGHT) != 0) - ((held_now & GW_BUTTON_LEFT) != 0);
}

int32_t gw_axis_y(void)
{
    return ((held_now & GW_BUTTON_DOWN) != 0) - ((held_now & GW_BUTTON_UP) != 0);
}
