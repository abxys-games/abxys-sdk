/* Kit, movement controllers: tuned movement for two kinds of characters, platformer and top-down; use them as they are
 * or change the parameters.
 * They only look at the buttons passed in (held) and do not read the input of the system, so unit tests can feed
 * buttons directly. Collision uses gw_tilemap (collide.h). */
#ifndef GW_KIT_MOVE_H
#define GW_KIT_MOVE_H

#include "../gw_api.h"
#include "collide.h"

GW_EXTERN_C_BEGIN

/* Events returned by step */
#define GW_MOVE_JUMPED (1u << 0) /* Jumped in this frame */
#define GW_MOVE_LANDED (1u << 1) /* Landed in this frame */
#define GW_MOVE_BUMPED (1u << 2) /* Hit something overhead */
#define GW_MOVE_WALLED (1u << 3) /* Hit a wall at the side */

/* Platformer: speeds up and slows down left and right, jumps with A (a short press gives a lower jump), can still jump
 * a few frames after leaving a platform (coyote time), and a jump pressed a few frames before landing takes effect. */
typedef struct gw_platformer {
    gw_fixed x, y, vx, vy;       /* Top left corner of the collision box, and velocity (pixels, 16.16) */
    int32_t w, h;                /* Collision box */
    gw_fixed run_speed, accel, decel;
    gw_fixed gravity, jump_speed, max_fall;
    uint8_t coyote_frames, buffer_frames;
    uint8_t on_ground;           /* Standing on a solid tile */
    uint8_t facing_left;
    uint8_t since_ground, buffered; /* Frames since leaving the ground, and frames for which the jump button is still
                                     * buffered */
    uint8_t jumping;             /* This jump is still rising and can be cut short by releasing the button */
    uint8_t prev_a;
} gw_platformer;

/* Collision box w x h with its top left corner at (x, y) (pixels). Default feel: runs at 2 pixels per frame, jumps
 * about 56 pixels high, coyote time 5 frames, jump buffer 6 frames. */
void gw_platformer_init(gw_platformer *p, int32_t x, int32_t y, int32_t w, int32_t h);
/* Once per frame: held is the buttons held (left and right, A to jump). Returns GW_MOVE_* events. */
uint32_t gw_platformer_step(gw_platformer *p, const gw_tilemap *map, uint32_t held);

/* Top-down: moves in eight directions, is not faster diagonally, and slides along walls. */
#define GW_FACE_RIGHT 0u
#define GW_FACE_DOWN  1u
#define GW_FACE_LEFT  2u
#define GW_FACE_UP    3u

typedef struct gw_topdown {
    gw_fixed x, y;
    int32_t w, h;
    gw_fixed speed;              /* 1.5 pixels per frame by default */
    uint8_t facing;              /* GW_FACE_*: direction of the last movement (the horizontal one when moving
                                  * diagonally) */
    uint8_t moving;
    uint16_t reserved;
} gw_topdown;

void gw_topdown_init(gw_topdown *t, int32_t x, int32_t y, int32_t w, int32_t h);
/* Once per frame; returns the GW_HIT_* mask of the walls hit (collide.h). */
uint32_t gw_topdown_step(gw_topdown *t, const gw_tilemap *map, uint32_t held);

GW_EXTERN_C_END

#endif
