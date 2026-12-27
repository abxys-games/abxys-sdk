/* Kit: movement controllers (see gw/kit/move.h). */
#include "gw/gw.h"

void gw_platformer_init(gw_platformer *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
    p->x = gw_fx_from_int(x);
    p->y = gw_fx_from_int(y);
    p->vx = p->vy = 0;
    p->w = w;
    p->h = h;
    p->run_speed = GW_FX(2);
    p->accel = GW_FX(0.25);
    p->decel = GW_FX(0.375);
    p->gravity = GW_FX(0.375);
    p->jump_speed = GW_FX(6.5);
    p->max_fall = GW_FX(8);
    p->coyote_frames = 5;
    p->buffer_frames = 6;
    p->on_ground = 0;
    p->facing_left = 0;
    p->since_ground = 255;
    p->buffered = 0;
    p->jumping = 0;
    p->prev_a = 0;
}

static gw_fixed approach_fx(gw_fixed v, gw_fixed target, gw_fixed step)
{
    if (v < target) {
        return v + step > target ? target : v + step;
    }
    return v - step < target ? target : v - step;
}

uint32_t gw_platformer_step(gw_platformer *p, const gw_tilemap *map, uint32_t held)
{
    uint32_t events = 0;
    int32_t dir = ((held & GW_BUTTON_RIGHT) != 0) - ((held & GW_BUTTON_LEFT) != 0);
    if (dir != 0) {
        p->facing_left = dir < 0;
        p->vx = approach_fx(p->vx, dir * p->run_speed, p->accel);
    } else {
        p->vx = approach_fx(p->vx, 0, p->decel);
    }
    /* Jump: a press starts the buffer; jumps if the buffer is still running while on the ground or shortly after
     * leaving it (coyote time) */
    int a = (held & GW_BUTTON_A) != 0;
    if (a && !p->prev_a) {
        p->buffered = p->buffer_frames;
    }
    p->prev_a = (uint8_t)a;
    if (p->buffered > 0 && (p->on_ground || p->since_ground <= p->coyote_frames)) {
        p->vy = -p->jump_speed;
        p->buffered = 0;
        p->jumping = 1;
        p->since_ground = 255;
        events |= GW_MOVE_JUMPED;
    } else if (p->buffered > 0) {
        p->buffered--;
    }
    /* The jump key is released while still rising: cut the jump short (a shorter press jumps lower) */
    if (p->jumping && !a && p->vy < 0) {
        p->vy /= 2;
        p->jumping = 0;
    }
    p->vy = p->vy + p->gravity > p->max_fall ? p->max_fall : p->vy + p->gravity;
    int was_ground = p->on_ground;
    uint32_t hit = gw_move_box(map, &p->x, &p->y, p->w, p->h, p->vx, p->vy);
    if (hit & (GW_HIT_LEFT | GW_HIT_RIGHT)) {
        p->vx = 0;
        events |= GW_MOVE_WALLED;
    }
    if (hit & GW_HIT_UP) {
        p->vy = 0;
        p->jumping = 0;
        events |= GW_MOVE_BUMPED;
    }
    if (hit & GW_HIT_DOWN) {
        p->vy = 0;
    }
    p->on_ground = (uint8_t)gw_box_on_ground(map, p->x, p->y, p->w, p->h);
    if (p->on_ground) {
        p->since_ground = 0;
        p->jumping = 0;
        if (!was_ground) {
            events |= GW_MOVE_LANDED;
        }
    } else if (p->since_ground < 255) {
        p->since_ground++;
    }
    return events;
}

void gw_topdown_init(gw_topdown *t, int32_t x, int32_t y, int32_t w, int32_t h)
{
    t->x = gw_fx_from_int(x);
    t->y = gw_fx_from_int(y);
    t->w = w;
    t->h = h;
    t->speed = GW_FX(1.5);
    t->facing = GW_FACE_DOWN;
    t->moving = 0;
    t->reserved = 0;
}

uint32_t gw_topdown_step(gw_topdown *t, const gw_tilemap *map, uint32_t held)
{
    int32_t dx = ((held & GW_BUTTON_RIGHT) != 0) - ((held & GW_BUTTON_LEFT) != 0);
    int32_t dy = ((held & GW_BUTTON_DOWN) != 0) - ((held & GW_BUTTON_UP) != 0);
    t->moving = dx != 0 || dy != 0;
    if (!t->moving) {
        return 0;
    }
    if (dx != 0) {
        t->facing = dx > 0 ? GW_FACE_RIGHT : GW_FACE_LEFT;
    } else {
        t->facing = dy > 0 ? GW_FACE_DOWN : GW_FACE_UP;
    }
    /* Diagonally, each axis is multiplied by 181/256 (about 1/sqrt(2)), so the speed is the same as going straight */
    gw_fixed s = dx != 0 && dy != 0 ? (gw_fixed)(((int64_t)t->speed * 181) >> 8) : t->speed;
    return gw_move_box(map, &t->x, &t->y, t->w, t->h, dx * s, dy * s);
}
