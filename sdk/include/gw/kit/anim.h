/* Kit, animation and easing: animation frames computed from the number of game frames, and curves for values that
 * change over time. Uses only integers and fixed-point numbers. */
#ifndef GW_KIT_ANIM_H
#define GW_KIT_ANIM_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* An asset with anim=walk:1-3@8 gets three constants in assets.h: ASSET_HERO_WALK_FIRST / _COUNT / _TICKS;
 * GW_ANIM(ASSET_HERO, WALK) expands to these three numbers, which go directly into first, count and ticks of the
 * functions below. */
#define GW_ANIM(asset, name) asset##_##name##_FIRST, asset##_##name##_COUNT, asset##_##name##_TICKS

/* The image frame to draw when the animation has reached game frame t: count frames starting at first, each shown for
 * ticks game frames.
 * It loops if loop is nonzero; otherwise it stays on the last frame when it has finished. Returns first if count or
 * ticks is 0.
 *     gw_image(ASSET_HERO, gw_anim_frame(GW_ANIM(ASSET_HERO, WALK), t, 1), x, y, 0); */
uint32_t gw_anim_frame(uint32_t first, uint32_t count, uint32_t ticks, uint32_t t, int loop);

/* An animation being played: remembers which one it is and for how long it has played. All zeros means "not
 * started". */
typedef struct gw_anim {
    uint16_t first, count, ticks;
    uint8_t loop;
    uint8_t playing;
    uint32_t t; /* Number of game frames since this animation started */
} gw_anim;

/* Switch to this animation, from its beginning. If the same one (same first, count, ticks and loop) is already playing,
 * it does not start again, so this can be called every frame. */
void gw_anim_play(gw_anim *a, uint32_t first, uint32_t count, uint32_t ticks, int loop);
/* Advance by one game frame; call it once per frame in game_update. */
void gw_anim_step(gw_anim *a);
/* The image frame to draw now. */
uint32_t gw_anim_now(const gw_anim *a);
/* Whether an animation that does not loop has finished (the last frame has also been shown for its full time). */
int gw_anim_done(const gw_anim *a);

/* ---- Easing ---- */

#define GW_EASE_LINEAR      0u /* Constant speed */
#define GW_EASE_IN          1u /* Slow, then fast (quadratic) */
#define GW_EASE_OUT         2u /* Fast, then slow (quadratic): interface sliding in, score popups */
#define GW_EASE_IN_OUT      3u /* Slow at both ends, fast in the middle */
#define GW_EASE_OUT_CUBIC   4u /* Fast, then slow, with a softer finish */
#define GW_EASE_OUT_BACK    5u /* Goes a little too far and comes back: panels popping up, emphasis */
#define GW_EASE_OUT_BOUNCE  6u /* Lands and bounces a few times */
#define GW_EASE_OUT_ELASTIC 7u /* Swings a few times like a spring, then stops */

/* t is the progress, 0..GW_FX_ONE (values outside are treated as the nearest end). Returns the eased progress: 0 at the
 * start and GW_FX_ONE at the end; BACK and ELASTIC go outside this range on the way. An unknown kind is treated as
 * LINEAR. */
gw_fixed gw_ease(uint32_t kind, gw_fixed t);
/* Go from "from" to "to" in duration frames; t is the current frame (returns "to" if t is not less than duration, or if
 * duration is 0).
 *     x = gw_tween(-100, 20, frames_since_open, 12, GW_EASE_OUT_BACK); */
int32_t gw_tween(int32_t from, int32_t to, uint32_t t, uint32_t duration, uint32_t kind);
/* Linear interpolation: t is the progress in 16.16; 0 gives a, GW_FX_ONE gives b. */
int32_t gw_lerp(int32_t a, int32_t b, gw_fixed t);
/* Move value towards target by step (without going past it): accelerating to a top speed, a camera that follows,
 * numbers that count up. */
int32_t gw_approach(int32_t value, int32_t target, int32_t step);

static inline int32_t gw_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t gw_max(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t gw_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int32_t gw_abs(int32_t v) { return v < 0 ? -v : v; }
static inline int32_t gw_sign(int32_t v) { return (v > 0) - (v < 0); }

GW_EXTERN_C_END

#endif
