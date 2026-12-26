/* 工具库·特效：粒子、震屏、闪屏、转场、飘字、逐字显示。
 * 特效只管画，不改游戏状态：随机数用各自的序列（不碰 gw_random），开关和强度不影响状态哈希。
 * 效果等级（gw_effects()）达到 GW_EFFECTS_ENHANCED 时自动加量：粒子翻倍并发光、飘字淡出代替闪烁。 */
#ifndef GW_KIT_FX_H
#define GW_KIT_FX_H

#include "../gw_api.h"
#include "../gw_math.h"

GW_EXTERN_C_BEGIN

/* ---- 粒子 ---- */

typedef struct gw_particle {
    gw_fixed x, y, vx, vy;       /* 位置和速度（像素，16.16） */
    gw_fixed gravity;            /* 每帧加到 vy */
    uint16_t age, life;          /* 已经活了几帧、一共活几帧 */
    gw_color color0, color1;     /* 出生和消失时的颜色，中间按年龄插值 */
    uint8_t size0, size1;        /* 出生和消失时的大小（像素，方块的边长） */
    uint8_t drag;                /* 每帧速度乘 (256 − drag) / 256 */
    uint8_t glow;                /* 非 0：加亮着画 */
} gw_particle;

/* 一次发射的参数。预设见下面的 gw_fx_*，也可以自己填。 */
typedef struct gw_emitter {
    uint16_t count;              /* 发几个（效果等级 2 以上翻倍） */
    uint16_t life_min, life_max; /* 活几帧 */
    gw_fixed speed_min, speed_max;
    int32_t angle, spread;       /* 方向（一圈 4096，0 朝右、1024 朝下）和散开的角度（全宽，4096 是四面八方） */
    gw_fixed gravity;
    uint8_t drag;
    uint8_t size_start, size_end;
    uint8_t glow;                /* 非 0：效果等级 2 以上时加亮着画（火花、爆炸） */
    gw_color color_start, color_end;
    uint8_t random_color;        /* 非 0：每个粒子在 color_start 和 color_end 之间随机取一种颜色，不随年龄变（彩纸） */
    uint8_t radius;              /* 发射点周围这么大的范围里随机出生 */
    uint16_t reserved;
} gw_emitter;

extern const gw_emitter gw_fx_sparks;    /* 火花：一小把亮黄的点，向上溅开 */
extern const gw_emitter gw_fx_explosion; /* 爆炸：橙红的碎片向四周炸开，慢慢变暗 */
extern const gw_emitter gw_fx_dust;      /* 尘土：落地、急停时脚下的一小团灰 */
extern const gw_emitter gw_fx_smoke;     /* 烟：慢慢升起、变大、变淡 */
extern const gw_emitter gw_fx_confetti;  /* 彩纸：各种颜色向上撒出再落下 */

/* 一组粒子。存储由游戏提供（静态数组），满了以后新发射的放不下就不发。 */
typedef struct gw_particles {
    gw_particle *items;
    uint16_t capacity, count;
    gw_rng rng;
} gw_particles;

void gw_particles_init(gw_particles *p, gw_particle *storage, uint32_t capacity, uint32_t seed);
/* 在 (x, y)（像素）按 e 发射一批。 */
void gw_particles_emit(gw_particles *p, const gw_emitter *e, int32_t x, int32_t y);
/* 每帧一次：移动、老化、清掉到时的。 */
void gw_particles_step(gw_particles *p);
/* 画出来（受绘制原点影响；结束时混合方式回到直接覆盖）。 */
void gw_particles_draw(const gw_particles *p);
void gw_particles_clear(gw_particles *p);

/* ---- 震屏、闪屏 ---- */

typedef struct gw_shake {
    uint16_t frames, left;
    uint8_t strength;
    int8_t dx, dy;
    uint8_t reserved;
    gw_rng rng;
} gw_shake;

/* 震 frames 帧，幅度从 strength 像素线性减到 0。 */
void gw_shake_start(gw_shake *s, uint32_t strength, uint32_t frames, uint32_t seed);
void gw_shake_step(gw_shake *s);
/* 这一帧的偏移，加到绘制原点上：gw_set_origin(-camera_x + s.dx, -camera_y + s.dy)。 */
static inline int32_t gw_shake_x(const gw_shake *s) { return s->dx; }
static inline int32_t gw_shake_y(const gw_shake *s) { return s->dy; }

typedef struct gw_flash {
    uint16_t frames, left;
    gw_color color;
    uint8_t alpha;
    uint8_t reserved;
} gw_flash;

/* 整屏闪一下：开始时不透明度 alpha（0–255），frames 帧里淡到 0。受击白闪、爆炸。 */
void gw_flash_start(gw_flash *f, gw_color color, uint32_t alpha, uint32_t frames);
void gw_flash_step(gw_flash *f);
/* 画在最上面（会把绘制原点设回 (0, 0)、混合方式设回直接覆盖）。 */
void gw_flash_draw(const gw_flash *f);

/* ---- 转场：先盖住屏幕，盖满的那一帧换场景，再揭开 ---- */

#define GW_TRANS_FADE 0u /* 渐暗再渐亮 */
#define GW_TRANS_WIPE 1u /* 从左往右擦过去 */
#define GW_TRANS_IRIS 2u /* 圆形收拢再张开 */

typedef struct gw_transition {
    uint8_t kind, phase;         /* phase：0 没有转场，1 盖上，2 揭开 */
    uint16_t frames, t;          /* 盖上和揭开各用几帧，这一段走到第几帧 */
    gw_color color;
} gw_transition;

void gw_transition_start(gw_transition *t, uint32_t kind, uint32_t frames, gw_color color);
/* 每帧一次。返回 1 的那一帧屏幕正好盖满：在这里换场景。 */
int gw_transition_step(gw_transition *t);
static inline int gw_transition_active(const gw_transition *t) { return t->phase != 0; }
/* 画场景之前调用：要被转场盖住的地方不画，转场时的绘制量不会比平时多出一整屏。gw_scenes_render 已经调了。 */
void gw_transition_clip(const gw_transition *t);
/* 画在最上面（会把绘制原点设回 (0, 0)、混合方式设回直接覆盖、裁剪设回整屏）。 */
void gw_transition_draw(const gw_transition *t);

/* ---- 飘字：得分、伤害数字从原地往上飘再消失 ---- */

#define GW_POPUPS 8

typedef struct gw_popup {
    int32_t x, y;
    uint16_t age, life;
    gw_color color;
    char text[14];
} gw_popup;

typedef struct gw_popups {
    gw_popup items[GW_POPUPS];
} gw_popups;

/* 在 (x, y) 冒出一行字（最多 13 字节），40 帧里往上飘 24 像素后消失。满了时替换最老的。 */
void gw_popup_add(gw_popups *p, int32_t x, int32_t y, const char *text, gw_color color);
void gw_popups_step(gw_popups *p);
/* 以 x 为中点画出来；最后 12 帧里淡出（效果等级 1 时改成闪烁）。 */
void gw_popups_draw(const gw_popups *p, gw_handle font);

/* ---- 逐字显示：对话框里的字一个一个出来 ---- */

typedef struct gw_typewriter {
    const char *text;
    uint32_t shown;              /* 已经显示的字节数（总在字符边界上） */
    uint16_t every, t;           /* 每几帧出一个字 */
} gw_typewriter;

void gw_typewriter_start(gw_typewriter *w, const char *text, uint32_t frames_per_char);
/* 每帧一次。返回 1 表示这一帧出了一个看得见的字（不是空格、换行）：可以在这里播打字音。 */
int gw_typewriter_step(gw_typewriter *w);
/* 一下子全部显示（玩家按 A 跳过）。 */
void gw_typewriter_skip(gw_typewriter *w);
int gw_typewriter_done(const gw_typewriter *w);
/* 在宽 w 的栏里画已经显示的部分（自动换行，规则同 gw_text_box），返回写了多高。 */
int32_t gw_typewriter_draw(const gw_typewriter *w, gw_handle font, int32_t x, int32_t y, int32_t width, gw_color color);

GW_EXTERN_C_END

#endif
