/* When frames take too long because of the drawing, the draw budget that the game sees goes down, and the game draws
 * fewer effects (docs/render-auto.md). It does not go up again during a game: effects that come and go in the middle of
 * a fight look worse than having one less. Only numbers in, numbers out, so that it can be tested with a made-up clock
 * (tests/sandbox/pace_test.c). */
#ifndef GWGO_PACE_H
#define GWGO_PACE_H

#include <stdint.h>

#define PACE_SKIP   60u /* the first frames of a game still load assets */
#define PACE_WINDOW 30u /* frames that are judged together */
#define PACE_SLOW   6u  /* this many late ones in a window are too many */

typedef struct {
    uint32_t budget; /* draw units per frame; 0 turns this off */
    uint32_t lowest; /* it never goes below this */
    uint32_t seen, frames, slow;
    uint64_t work, render, draw; /* of the late frames in the window */
} pace;

static inline void pace_start(pace *p, uint32_t budget)
{
    *p = (pace){.budget = budget, .lowest = budget / 4u};
}

/* After each frame: how long the update and the drawing took together, how long the drawing took, what it cost, and how
 * long a frame may take (all times in microseconds). Returns 1 when the budget has gone down. */
static inline int pace_frame(pace *p, uint32_t work, uint32_t render, uint32_t draw, uint32_t period)
{
    if (p->budget == 0u || ++p->seen <= PACE_SKIP) {
        return 0;
    }
    if (work > period) {
        p->slow++;
        p->work += work;
        p->render += render;
        p->draw += draw;
    }
    if (++p->frames < PACE_WINDOW) {
        return 0;
    }
    const uint32_t slow = p->slow;
    const uint64_t spent = p->work, drawing = p->render, units = p->draw;
    p->frames = p->slow = 0;
    p->work = p->render = p->draw = 0;
    /* Drawing less does not help when most of the time goes to something else */
    if (slow < PACE_SLOW || drawing * 2u < spent || p->budget <= p->lowest) {
        return 0;
    }
    /* What fits into a frame at the speed of the late frames, with a fifth kept free; at least a tenth less than before,
     * and at most half at once: a single hitch must not take all the effects away */
    const uint64_t other = (spent - drawing) / slow, room = other < period ? period - other : 0u;
    uint64_t fits = drawing != 0u ? units * room / drawing * 4u / 5u : 0u;
    const uint64_t most = p->budget - p->budget / 10u, least = p->budget / 2u;
    fits = fits > most ? most : fits < least ? least : fits;
    p->budget = (uint32_t)(fits > p->lowest ? fits : p->lowest);
    return 1;
}

/* The budget to start the next game with: what this one ended with; after a game of at least a minute that did not go
 * down, a tenth of the measured budget more, up to the measured one. The game may have written now itself. */
static inline uint32_t pace_next(uint32_t measured, uint32_t started, uint32_t now, uint32_t frames)
{
    const uint32_t lowest = measured / 4u;
    if (now == 0u || frames < 3600u) {
        return started;
    }
    uint64_t next = now < started ? now : (uint64_t)started + measured / 10u;
    next = next < lowest ? lowest : next;
    return next > measured ? measured : (uint32_t)next;
}

#endif
