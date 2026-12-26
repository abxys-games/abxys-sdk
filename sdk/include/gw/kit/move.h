/* 工具库·移动控制器：平台跳跃和俯视两种角色的手感都调好了，直接用或者改参数。
 * 只看传进来的按键（held），不读系统的输入，所以单元测试能直接喂按键。碰撞用 gw_tilemap（collide.h）。 */
#ifndef GW_KIT_MOVE_H
#define GW_KIT_MOVE_H

#include "../gw_api.h"
#include "collide.h"

GW_EXTERN_C_BEGIN

/* step 返回的事件 */
#define GW_MOVE_JUMPED (1u << 0) /* 这一帧起跳了 */
#define GW_MOVE_LANDED (1u << 1) /* 这一帧落地了 */
#define GW_MOVE_BUMPED (1u << 2) /* 撞到头顶 */
#define GW_MOVE_WALLED (1u << 3) /* 撞到侧面的墙 */

/* 平台跳跃：左右加速和减速、A 跳（按得短跳得低）、离开平台后几帧内还能跳（土狼时间）、落地前几帧按的跳会生效。 */
typedef struct gw_platformer {
    gw_fixed x, y, vx, vy;       /* 碰撞框左上角和速度（像素，16.16） */
    int32_t w, h;                /* 碰撞框 */
    gw_fixed run_speed, accel, decel;
    gw_fixed gravity, jump_speed, max_fall;
    uint8_t coyote_frames, buffer_frames;
    uint8_t on_ground;           /* 站在实心的瓦片上 */
    uint8_t facing_left;
    uint8_t since_ground, buffered; /* 离地几帧了、跳跃键还缓冲几帧 */
    uint8_t jumping;             /* 这次跳跃还在上升，可以被松键截短 */
    uint8_t prev_a;
} gw_platformer;

/* 碰撞框 w × h，左上角在 (x, y)（像素）。默认手感：跑 2 像素/帧、跳起约 56 像素、土狼时间 5 帧、跳跃缓冲 6 帧。 */
void gw_platformer_init(gw_platformer *p, int32_t x, int32_t y, int32_t w, int32_t h);
/* 每帧一次：held 是按住的键（左右、A 跳）。返回 GW_MOVE_* 事件。 */
uint32_t gw_platformer_step(gw_platformer *p, const gw_tilemap *map, uint32_t held);

/* 俯视：八个方向走，斜着走不更快，贴着墙滑。 */
#define GW_FACE_RIGHT 0u
#define GW_FACE_DOWN  1u
#define GW_FACE_LEFT  2u
#define GW_FACE_UP    3u

typedef struct gw_topdown {
    gw_fixed x, y;
    int32_t w, h;
    gw_fixed speed;              /* 默认 1.5 像素/帧 */
    uint8_t facing;              /* GW_FACE_*：最后一次移动的方向（斜着走时按横向） */
    uint8_t moving;
    uint16_t reserved;
} gw_topdown;

void gw_topdown_init(gw_topdown *t, int32_t x, int32_t y, int32_t w, int32_t h);
/* 每帧一次，返回撞墙的 GW_HIT_* 掩码（collide.h）。 */
uint32_t gw_topdown_step(gw_topdown *t, const gw_tilemap *map, uint32_t held);

GW_EXTERN_C_END

#endif
