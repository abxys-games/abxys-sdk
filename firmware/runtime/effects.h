/* Which of the effects that a game declares ("effects" in game.json) are on: as many as fit into the draw budget, the most
 * important first (docs/sdk-and-abi.md). Only numbers in, numbers out, so that it can be tested on its own
 * (tests/sandbox/effects_test.c). */
#ifndef GWGO_EFFECTS_H
#define GWGO_EFFECTS_H

#include <stdint.h>

#include "gw/gw_api.h"

/* pixels: physical pixels of the picture of the game. A fifth of the budget is not handed out: the declared numbers are
 * rounded, and not every scene was measured. An effect that does not fit is left out, and a cheaper one after it can still
 * be on. Returns one bit per effect. */
static inline uint32_t effects_fit(const gw_effect_list *list, uint32_t pixels, uint32_t budget)
{
    const uint32_t count = list->count < GW_EFFECTS_MAX ? list->count : GW_EFFECTS_MAX;
    int64_t room = (int64_t)(budget / 5u * 4u) - (int64_t)((uint64_t)list->base * pixels / 256u);
    uint32_t on = 0;
    for (uint32_t i = 0; i < count; i++) {
        const int64_t need = (int64_t)((uint64_t)list->cost[i] * pixels / 256u);
        if (need <= room) {
            room -= need;
            on |= 1u << i;
        }
    }
    return on;
}

#endif
