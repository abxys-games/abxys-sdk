/* 工具库·动画和缓动：按帧数算动画帧，数值随时间变化的曲线。只用整数和定点数。 */
#ifndef GW_KIT_ANIM_H
#define GW_KIT_ANIM_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* 素材里写的 anim=walk:1-3@8 在 assets.h 里是 ASSET_HERO_WALK_FIRST / _COUNT / _TICKS 三个常量；
 * GW_ANIM(ASSET_HERO, WALK) 展开成这三个数，直接填进下面函数的 first、count、ticks。 */
#define GW_ANIM(asset, name) asset##_##name##_FIRST, asset##_##name##_COUNT, asset##_##name##_TICKS

/* 动画播到第 t 个游戏帧时该画的图像帧：从 first 起的 count 帧，每帧显示 ticks 个游戏帧。
 * loop 非 0 时循环；否则播完停在最后一帧。count 或 ticks 为 0 时返回 first。
 *     gw_image(ASSET_HERO, gw_anim_frame(GW_ANIM(ASSET_HERO, WALK), t, 1), x, y, 0); */
uint32_t gw_anim_frame(uint32_t first, uint32_t count, uint32_t ticks, uint32_t t, int loop);

/* 一个正在播放的动画：记着播的是哪一段、播了多久。全部填 0 就是“还没播”。 */
typedef struct gw_anim {
    uint16_t first, count, ticks;
    uint8_t loop;
    uint8_t playing;
    uint32_t t; /* 这一段开始后的游戏帧数 */
} gw_anim;

/* 换成播这一段，从头开始；已经在播同一段（first、count、ticks、loop 都相同）时不重来，所以可以每帧都调。 */
void gw_anim_play(gw_anim *a, uint32_t first, uint32_t count, uint32_t ticks, int loop);
/* 推进一个游戏帧；每帧在 game_update 里调一次。 */
void gw_anim_step(gw_anim *a);
/* 现在该画的图像帧。 */
uint32_t gw_anim_now(const gw_anim *a);
/* 不循环的动画有没有播完（最后一帧也显示够了）。 */
int gw_anim_done(const gw_anim *a);

/* ---- 缓动 ---- */

#define GW_EASE_LINEAR      0u /* 匀速 */
#define GW_EASE_IN          1u /* 先慢后快（二次） */
#define GW_EASE_OUT         2u /* 先快后慢（二次）：界面滑入、飘字 */
#define GW_EASE_IN_OUT      3u /* 两头慢中间快 */
#define GW_EASE_OUT_CUBIC   4u /* 先快后慢，收得更缓 */
#define GW_EASE_OUT_BACK    5u /* 冲过头一点再回来：弹出的面板、强调 */
#define GW_EASE_OUT_BOUNCE  6u /* 落地弹几下 */
#define GW_EASE_OUT_ELASTIC 7u /* 像弹簧一样晃几下停住 */

/* t 是进度，0..GW_FX_ONE（超出的按两端算）；返回缓动后的进度，起点 0、终点 GW_FX_ONE，
 * BACK 和 ELASTIC 中途会超出这个范围。不认识的 kind 按 LINEAR。 */
gw_fixed gw_ease(uint32_t kind, gw_fixed t);
/* 从 from 变到 to：共 duration 帧，现在是第 t 帧（t 不小于 duration 时返回 to；duration 为 0 时返回 to）。
 *     x = gw_tween(-100, 20, frames_since_open, 12, GW_EASE_OUT_BACK); */
int32_t gw_tween(int32_t from, int32_t to, uint32_t t, uint32_t duration, uint32_t kind);
/* 线性插值：t 是 16.16 的进度，0 得 a，GW_FX_ONE 得 b。 */
int32_t gw_lerp(int32_t a, int32_t b, gw_fixed t);
/* value 向 target 靠近 step（不越过）：加速到最大速度、镜头跟随、数字滚动。 */
int32_t gw_approach(int32_t value, int32_t target, int32_t step);

static inline int32_t gw_min(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t gw_max(int32_t a, int32_t b) { return a > b ? a : b; }
static inline int32_t gw_clamp(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int32_t gw_abs(int32_t v) { return v < 0 ? -v : v; }
static inline int32_t gw_sign(int32_t v) { return (v > 0) - (v < 0); }

GW_EXTERN_C_END

#endif
