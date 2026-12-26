/* 游戏开发用的 C 接口。游戏只需要包含这一个头文件，实现下面三个回调：
 *
 *     #include <gw/gw.h>
 *     void game_init(void)   { ... }   // 启动时调用一次
 *     void game_update(void) { ... }   // 每帧一次，固定步长，处理输入和逻辑
 *     void game_render(void) { ... }   // 每帧一次，在 update 之后绘制整屏
 *
 * SDK 提供 gw_main（ABI 入口），收到事件后调用这些回调；全局变量 gw 指向系统函数表。
 * 下面的 gw_* 内联函数是函数表的简写，也可以直接用 gw->gfx->... 调用。 */
#ifndef GW_H
#define GW_H

#include "gw_api.h"
#include "gw_math.h"

GW_EXTERN_C_BEGIN

/* 系统函数表，在 game_init 之前设置好。 */
extern const gw_api *gw;

void game_init(void);
void game_update(void);
void game_render(void);
/* 可选：其他事件（GW_EVENT_SUSPEND、GW_EVENT_EXIT_REQUESTED 等）。不实现时忽略这些事件。 */
void game_event(gw_event ev, uint32_t arg);

/* ---- 屏幕和颜色 ---- */

/* 画面的高度：两个档位都是 240。宽度随档位和屏幕变（经典档 320，现代档 240–427），用 gw_width() 取；
 * 游戏的场地、关卡的大小是游戏自己的常量，不要拿画面宽度当场地宽度（宽度只能影响画什么）。 */
#define GW_SCREEN_HEIGHT 240

/* 颜色，分量是 0–255。 */
#define GW_RGB(r, g, b) ((gw_color)((((uint32_t)(r) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(b) & 0xFFu)))

/* 默认调色板里有名字的 15 种颜色（索引 1–15），文本像素图里用括号中的字母表示。 */
#define GW_BLACK      GW_RGB(0x00, 0x00, 0x00) /* k */
#define GW_DARK_GRAY  GW_RGB(0x55, 0x55, 0x60) /* d */
#define GW_LIGHT_GRAY GW_RGB(0xAA, 0xAA, 0xB4) /* l */
#define GW_WHITE      GW_RGB(0xFF, 0xFF, 0xFF) /* w */
#define GW_RED        GW_RGB(0xE8, 0x38, 0x38) /* r */
#define GW_ORANGE     GW_RGB(0xF8, 0x90, 0x30) /* o */
#define GW_YELLOW     GW_RGB(0xF8, 0xE0, 0x48) /* y */
#define GW_GREEN      GW_RGB(0x48, 0xC8, 0x48) /* g */
#define GW_DARK_GREEN GW_RGB(0x20, 0x78, 0x40) /* e */
#define GW_CYAN       GW_RGB(0x48, 0xD0, 0xE8) /* c */
#define GW_BLUE       GW_RGB(0x30, 0x60, 0xE0) /* b */
#define GW_NAVY       GW_RGB(0x18, 0x28, 0x78) /* n */
#define GW_PURPLE     GW_RGB(0x90, 0x48, 0xC8) /* p */
#define GW_PINK       GW_RGB(0xF0, 0x70, 0xB8) /* m */
#define GW_BROWN      GW_RGB(0xA0, 0x68, 0x30) /* t */

/* ---- 绘制 ---- */

static inline gw_rect gw_make_rect(int32_t x, int32_t y, int32_t w, int32_t h)
{
    gw_rect r = {(int16_t)x, (int16_t)y, (int16_t)w, (int16_t)h};
    return r;
}

/* 整屏填色，不受裁剪区影响。 */
static inline void gw_clear(gw_color c) { gw->gfx->clear(c); }
static inline void gw_fill_rect(int32_t x, int32_t y, int32_t w, int32_t h, gw_color c)
{
    gw->gfx->fill_rect(gw_make_rect(x, y, w, h), c);
}
/* 之后的绘制只落在这个矩形内；gw_reset_clip 恢复整屏。 */
static inline void gw_set_clip(int32_t x, int32_t y, int32_t w, int32_t h)
{
    gw->gfx->set_clip(gw_make_rect(x, y, w, h));
}
/* 画面的宽和高（经典档 320×240；现代档高 240，宽 240–427）。 */
static inline int32_t gw_width(void) { return (int32_t)gw->sys->screen_width(); }
static inline int32_t gw_height(void) { return (int32_t)gw->sys->screen_height(); }
static inline void gw_reset_clip(void) { gw_set_clip(0, 0, gw_width(), gw_height()); }
/* 用系统字体写字，每个字符 6×8 像素。 */
static inline void gw_text(int32_t x, int32_t y, const char *text, gw_color c)
{
    gw->gfx->draw_text(0, x, y, text, c);
}
/* 按 printf 格式写字，结果最长 127 个字符。 */
void gw_textf(int32_t x, int32_t y, gw_color c, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
/* 用字体资源（素材里的 font 块，或从空格开始每个字符一帧的图像）写字；font 为 0 时用系统字体。 */
static inline void gw_text_font(gw_handle font, int32_t x, int32_t y, const char *text, gw_color c)
{
    gw->gfx->draw_text(font, x, y, text, c);
}
void gw_textf_font(gw_handle font, int32_t x, int32_t y, gw_color c, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));
/* 文字最长一行的宽度（像素），用来居中或右对齐；font 为 0 时按系统字体算。 */
int32_t gw_text_width(gw_handle font, const char *text);
static inline void gw_image(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags)
{
    gw->gfx->draw_image(image, frame, x, y, flags);
}
static inline void gw_tiles(gw_handle tiles, const uint8_t *map, uint32_t map_w, uint32_t map_h,
                            int32_t x, int32_t y)
{
    gw->gfx->draw_tiles(tiles, map, map_w, map_h, x, y);
}


/* ---- 图元 ---- */

static inline void gw_pixel(int32_t x, int32_t y, gw_color c) { gw->gfx->fill_rect(gw_make_rect(x, y, 1, 1), c); }
/* 线段，两个端点都画。 */
static inline void gw_line(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color c)
{
    gw->gfx->draw_line(x0, y0, x1, y1, c);
}
/* 矩形框（1 像素宽）；实心的用 gw_fill_rect。 */
static inline void gw_draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, gw_color c)
{
    gw->gfx->draw_rect(gw_make_rect(x, y, w, h), c);
}
/* 圆心 (cx, cy)，半径 r（直径 2r + 1 个像素）。 */
static inline void gw_draw_circle(int32_t cx, int32_t cy, int32_t r, gw_color c) { gw->gfx->draw_circle(cx, cy, r, c, 0); }
static inline void gw_fill_circle(int32_t cx, int32_t cy, int32_t r, gw_color c) { gw->gfx->draw_circle(cx, cy, r, c, 1); }
static inline void gw_fill_triangle(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color c)
{
    gw->gfx->fill_triangle(x0, y0, x1, y1, x2, y2, c);
}

/* ---- 绘制状态：设置后一直有效，用完要改回去 ---- */

/* 之后画的东西都偏移 (x, y)：镜头用 gw_set_origin(-camera_x, -camera_y)，画界面前 gw_set_origin(0, 0)。
 * gw_clear 和裁剪区不受影响。 */
static inline void gw_set_origin(int32_t x, int32_t y) { gw->gfx->set_origin(x, y); }
/* 之后画的东西半透明，alpha 0（看不见）到 255（不透明）；实际有 33 档。 */
static inline void gw_blend_alpha(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_ALPHA, alpha); }
/* 之后画的东西加亮下面的颜色（发光、火花、光柱），alpha 是强度。 */
static inline void gw_blend_add(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_ADD, alpha); }
/* 之后画的东西和下面的颜色相乘：白色不变、黑色变黑。光照遮罩、整体变暗、给画面染色用，alpha 是强度。 */
static inline void gw_blend_multiply(uint32_t alpha) { gw->gfx->set_blend(GW_BLEND_MULTIPLY, alpha); }
/* 恢复成直接覆盖。 */
static inline void gw_blend_none(void) { gw->gfx->set_blend(GW_BLEND_NONE, 255); }

/* ---- 图像的其他画法 ---- */

/* 图像一帧的宽和高；不是有效的图像时都是 0。 */
static inline int32_t gw_image_width(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.width;
}
static inline int32_t gw_image_height(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.height;
}
static inline uint32_t gw_image_frames(gw_handle image)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    return info.frames;
}
/* 画在 (x, y)、其他参数都是默认值的 gw_image_draw：拿它当起点，再改要用的字段，最后交给 gw_image_ex。
 *     gw_image_draw d = gw_image_draw_at(x, y);
 *     d.angle = angle; d.origin_x = 8; d.origin_y = 8;
 *     gw_image_ex(img, frame, &d);
 * 各字段的含义见 gw_api.h 的 gw_image_draw。 */
static inline gw_image_draw gw_image_draw_at(int32_t x, int32_t y)
{
    gw_image_draw d = {sizeof(gw_image_draw), x, y, {0, 0, 0, 0}, 0, 0, 0, 0, 0, 0, 0};
    return d;
}
static inline void gw_image_ex(gw_handle image, uint32_t frame, const gw_image_draw *draw)
{
    gw->gfx->draw_image_ex(image, frame, draw);
}
/* 把图像里不透明的像素都画成 color：受击闪白、影子、剪影。 */
static inline void gw_image_tinted(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags, gw_color color)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.flags = flags | GW_DRAW_TINT;
    d.tint = color;
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* 只画一帧里的一块 (sx, sy, sw, sh)，左上角在 (x, y)：血条、进度条、大图的一部分。 */
static inline void gw_image_part(gw_handle image, uint32_t frame, int32_t sx, int32_t sy, int32_t sw, int32_t sh, int32_t x,
                                 int32_t y)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.src = gw_make_rect(sx, sy, sw, sh);
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* 绕图像的中心旋转和缩放，中心画在 (cx, cy)。angle 一圈 4096，朝向与 gw_cos / gw_sin 一致（屏幕上顺时针）；
 * scale 是 16.16 定点数，GW_FX_ONE 是原大，GW_FX(2) 是两倍。 */
static inline void gw_image_rotated(gw_handle image, uint32_t frame, int32_t cx, int32_t cy, int32_t angle, gw_fixed scale)
{
    gw_image_info info = {0, 0, 0, 0};
    (void)gw->gfx->image_info(image, &info);
    gw_image_draw d = gw_image_draw_at(cx, cy);
    d.origin_x = (int16_t)(info.width / 2);
    d.origin_y = (int16_t)(info.height / 2);
    d.scale_x = scale;
    d.scale_y = scale;
    d.angle = angle;
    gw->gfx->draw_image_ex(image, frame, &d);
}
/* 放大或缩小，左上角在 (x, y)。 */
static inline void gw_image_scaled(gw_handle image, uint32_t frame, int32_t x, int32_t y, gw_fixed scale)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.scale_x = scale;
    d.scale_y = scale;
    gw->gfx->draw_image_ex(image, frame, &d);
}

/* ---- 渐变、瓦片层 ---- */

/* 渐变填色：从 from 到 to，flags 可以是 GW_GRADIENT_HORIZONTAL（从左到右，不写是从上到下）、GW_GRADIENT_DITHER（抖动，减轻色带）。 */
static inline void gw_gradient(int32_t x, int32_t y, int32_t w, int32_t h, gw_color from, gw_color to, uint32_t flags)
{
    gw->gfx->fill_gradient(gw_make_rect(x, y, w, h), from, to, flags);
}
/* 把 16 位格子的地图画在 (x, y)（和别的绘制一样受绘制原点影响，镜头能带着它走）：格子的低 12 位 n 画瓦片图的第 n-1 帧
 * （0 是空），可以带 GW_TILE_FLIP_X / GW_TILE_FLIP_Y。卷动、循环、逐行偏移用 gw_draw_layer。 */
static inline void gw_draw_map(gw_handle tiles, const uint16_t *map, uint32_t map_w, uint32_t map_h, int32_t x, int32_t y)
{
    gw_image_info info = {0, 0, 0, 0};
    gw->gfx->image_info(tiles, &info);
    gw_tile_layer l = {sizeof(gw_tile_layer), tiles, map, (uint16_t)map_w, (uint16_t)map_h,
                       gw_make_rect(x, y, (int32_t)(map_w * info.width), (int32_t)(map_h * info.height)), 0, 0, 0, 0};
    gw->gfx->draw_tile_layer(&l);
}
/* 完整的参数：gw_tile_layer l = {sizeof(l), tiles, map, map_w, map_h, dest, scroll_x, scroll_y, line_scroll, flags}; 见 gw_api.h。 */
static inline void gw_draw_layer(const gw_tile_layer *layer) { gw->gfx->draw_tile_layer(layer); }

/* ---- 离屏画布 ---- */

/* 新建一块 width × height 的画布（像素格式和屏幕相同，从游戏的堆里分配 width × height × 2 字节，现代档 × 4，开始是全黑的）；
 * 失败返回 0。 */
static inline gw_handle gw_canvas(uint32_t width, uint32_t height) { return gw->gfx->canvas_create(width, height); }
static inline void gw_canvas_free(gw_handle canvas) { gw->gfx->canvas_free(canvas); }
/* 之后画进这块画布；gw_set_target(0) 回到屏幕（每帧的 game_render 结束时也会自动回到屏幕）。 */
static inline void gw_set_target(gw_handle canvas) { gw->gfx->set_target(canvas); }
/* 把画布原样画在 (x, y)。缩放、旋转、半透明（先 gw_blend_alpha）、品红色透明（GW_DRAW_KEYED）用 gw_draw_canvas_ex。 */
static inline void gw_draw_canvas(gw_handle canvas, int32_t x, int32_t y)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    gw->gfx->draw_canvas(canvas, &d);
}
static inline void gw_draw_canvas_ex(gw_handle canvas, const gw_image_draw *draw) { gw->gfx->draw_canvas(canvas, draw); }
/* 把自己算出的一块 RGB565 像素画在 (x, y)，scale 是放大倍数（16.16，GW_FX_ONE 原大）：低分辨率算、放大了画。 */
static inline void gw_draw_pixels(const gw_color *pixels, uint32_t width, uint32_t height, int32_t x, int32_t y, gw_fixed scale)
{
    gw_image_draw d = gw_image_draw_at(x, y);
    d.scale_x = scale;
    d.scale_y = scale;
    gw->gfx->draw_pixels(pixels, width, height, &d);
}

/* ---- 高清（ABI 2.1，规则见 gw_api.h 的“画面模式”和 gw_shape） ----
 * 游戏在 game.json 的 "screens" 里写做了哪几层，系统选能用的最高一层（玩家可以在系统菜单里改成像素）。
 * 每帧（或 GW_EVENT_MENU_CLOSED 时）看 gw_screen_mode()，布局按 gw_width()、gw_height() 算。 */

/* 现在的画面模式：GW_SCREEN_PIXEL、GW_SCREEN_HD、GW_SCREEN_NATIVE。 */
static inline uint32_t gw_screen_mode(void) { return gw->sys->info(GW_INFO_SCREEN_MODE); }
/* 原生模式（ABI 2.16）用的是哪一档画布：按 gw_width() 分，GW_RATIO_4_3（640 宽）、GW_RATIO_3_2（720）、GW_RATIO_16_9（853）。
 * 不是原生模式时是 GW_RATIO_NONE。 */
#define GW_RATIO_NONE 0u
#define GW_RATIO_4_3  1u
#define GW_RATIO_3_2  2u
#define GW_RATIO_16_9 3u
static inline uint32_t gw_ratio(void)
{
    if (gw_screen_mode() != GW_SCREEN_NATIVE) {
        return GW_RATIO_NONE;
    }
    uint32_t w = gw->sys->screen_width();
    return w == GW_NATIVE_WIDTH_4_3 ? GW_RATIO_4_3 : w == GW_NATIVE_WIDTH_3_2 ? GW_RATIO_3_2 : GW_RATIO_16_9;
}
/* 高清或原生模式的倍数向上取整（RG34XX 的高清是 2，1080 行的屏是 5），不能高清的设备是 1。挑素材、定线宽用。 */
static inline uint32_t gw_density(void) { return gw->sys->info(GW_INFO_DENSITY); }
/* 系统的语言（ABI 2.7）：GW_LANG_EN、GW_LANG_ZH_HANS……；不认识的编号按英文显示。文字按语言各放一组：
 *   static const char *const hello[] = {"Hello", "你好"};
 *   uint32_t l = gw_language(); gw_text(..., hello[l < 2 ? l : 0], ...);
 * 只能决定画什么字，不得影响游戏逻辑。 */
static inline uint32_t gw_language(void) { return gw->sys->info(GW_INFO_LANGUAGE); }
/* 高清模式的精确倍数（ABI 2.5，16.16）：RG34XX 是 2.0，1080 行的屏是 4.5；能用原生模式的游戏是原生的倍数（RG34XX 是 1.0）。 */
static inline gw_fixed gw_scale(void)
{
    uint32_t s = gw->sys->info(GW_INFO_SCALE);
    return (gw_fixed)(s != 0 ? s : GW_FX_ONE);
}
/* 这是哪一款设备（"rg34xx"、"gnw-zelda"）：画按键图之类和机型有关的东西用。 */
static inline const char *gw_device(void) { return gw->sys->device(); }
/* 机身和按键的样子（ABI 2.4，见 gw_api.h 的 gw_layout）：画按键提示图用；不知道机身样子的设备返回 NULL。 */
static inline const gw_layout *gw_layout_info(void) { return GW_HAS(gw->sys, layout) ? gw->sys->layout() : 0; }
/* 打开系统菜单的那个键印的名字（ABI 2.4）：G&W 是 "GAME"，RG34XX 是 "MENU"。提示“按某键调音量”时用它。 */
static inline const char *gw_menu_key_name(void) { return GW_HAS(gw->sys, menu_key) ? gw->sys->menu_key() : "MENU"; }
/* 一个键在这台设备上印的名字（RG34XX 的 L1 是 "L"）；不知道时是通常的叫法（"A"、"L1"、"START"、"UP"）。 */
static inline const char *gw_button_name(uint32_t button)
{
    static const char *const names[14] = {"UP",     "DOWN", "LEFT", "RIGHT", "A",  "B",  "START",
                                          "SELECT", "X",    "Y",    "L1",    "R1", "L2", "R2"};
    const gw_layout *l = gw_layout_info();
    for (uint32_t i = 0; l != 0 && i < l->key_count; i++) {
        if (l->keys[i].button == button) {
            return l->keys[i].name;
        }
    }
    for (uint32_t i = 0; i < 14u; i++) {
        if (button == (1u << i)) {
            return names[i];
        }
    }
    return "?";
}
/* 画一个形状（gw_shape）。常用的几种见下面的 gw_shape_*，拿到后可以再改字段。 */
static inline void gw_fill_shape(const gw_shape *s) { gw->gfx->fill_shape(s); }
/* 全部填 0、设好 size、kind 和颜色的 gw_shape（C 和 C++ 都能用）。 */
static inline gw_shape gw_shape_new(uint32_t kind, gw_color c)
{
    gw_shape s;
    uint8_t *p = (uint8_t *)&s;
    for (uint32_t i = 0; i < sizeof(s); i++) {
        p[i] = 0;
    }
    s.size = sizeof(s);
    s.kind = (uint8_t)kind;
    s.color0 = c;
    return s;
}
/* 抗锯齿的圆角矩形：左上角 (x, y)，宽 w、高 h，圆角半径 r，都是 16.16 的逻辑坐标（GW_FX(10.5)、gw_fx_from_int(10)）。 */
static inline gw_shape gw_shape_rect(gw_fixed x, gw_fixed y, gw_fixed w, gw_fixed h, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_RECT, c);
    s.x0 = x;
    s.y0 = y;
    s.x1 = x + w;
    s.y1 = y + h;
    s.radius = r;
    return s;
}
/* 抗锯齿的圆：圆心 (cx, cy)，半径 r。 */
static inline gw_shape gw_shape_circle(gw_fixed cx, gw_fixed cy, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_CIRCLE, c);
    s.x0 = cx;
    s.y0 = cy;
    s.radius = r;
    return s;
}
/* 一团柔光：圆心最亮，往外按先快后慢的曲线淡到半径处消失。一般先 gw_blend_add 再画。 */
static inline gw_shape gw_shape_glow(gw_fixed cx, gw_fixed cy, gw_fixed r, gw_color c)
{
    gw_shape s = gw_shape_circle(cx, cy, r, c);
    s.feather = r;
    s.edge_curve = GW_CURVE_EASE_IN;
    return s;
}
/* 抗锯齿的线段：从 (x0, y0) 到 (x1, y1)，宽 width，两头是半圆。 */
static inline gw_shape gw_shape_line(gw_fixed x0, gw_fixed y0, gw_fixed x1, gw_fixed y1, gw_fixed width, gw_color c)
{
    gw_shape s = gw_shape_new(GW_SHAPE_LINE, c);
    s.x0 = x0;
    s.y0 = y0;
    s.x1 = x1;
    s.y1 = y1;
    s.radius = width / 2;
    return s;
}
/* 高清的离屏画布（逻辑大小 w × h，按物理像素存），模糊（泛光用）。 */
static inline gw_handle gw_canvas_hd(uint32_t width, uint32_t height) { return gw->gfx->canvas_create_hd(width, height); }
static inline void gw_canvas_blur(gw_handle canvas, gw_fixed radius) { gw->gfx->canvas_blur(canvas, radius); }

/* ---- 平滑字（ABI 2.3，规则见 gw_api.h 的 draw_text_ex） ----
 * 素材里放 NAME.sdkfont（内容 "noto-sans-sc 16"：SDK 自带的中英文无衬线体，16 是每 em 的逻辑像素）或 NAME@16.ttf，
 * 编出的字体按画面的倍数用对应密度的字形，高清模式下按物理像素画，宽度各密度相同。gw_text_font 也能用它。 */

/* 全部填 0、设好 size、位置（第一行行顶的左端，16.16 的逻辑坐标）和颜色的 gw_text_draw（C 和 C++ 都能用）。 */
static inline gw_text_draw gw_text_draw_new(gw_fixed x, gw_fixed y, gw_color c)
{
    gw_text_draw d;
    uint8_t *p = (uint8_t *)&d;
    for (uint32_t i = 0; i < sizeof(d); i++) {
        p[i] = 0;
    }
    d.size = sizeof(d);
    d.x = x;
    d.y = y;
    d.color = c;
    return d;
}
/* 按 d 写字：位置可以是小数，可以带阴影（GW_TEXT_SHADOW）和描边（GW_TEXT_OUTLINE）。 */
static inline void gw_text_ex(gw_handle font, const char *text, const gw_text_draw *d) { gw->gfx->draw_text_ex(font, text, d); }
/* 文字最长一行的宽度，16.16 的逻辑像素（居中：x = (gw_fx_from_int(gw_width()) - w) / 2）。 */
static inline gw_fixed gw_text_width_ex(gw_handle font, const char *text) { return gw->gfx->text_width_ex(font, text); }

/* ---- 资源（由 gw pack 编译进游戏包，按名字打开） ---- */

static inline gw_handle gw_asset(const char *name) { return gw->assets->open(name); }
/* 现在就把一个图像或音效读进内存，免得第一次用到的那一帧去读存储卡。在 game_init 里调用。 */
static inline int32_t gw_preload(gw_handle asset) { return gw->assets->preload(asset); }
/* 预加载句柄 1..count 的全部资源：gw_preload_all(ASSET_COUNT)（ASSET_COUNT 在生成的 assets.h 里）。 */
static inline void gw_preload_all(uint32_t count)
{
    for (gw_handle h = 1; h <= count; h++) {
        (void)gw->assets->preload(h);
    }
}
/* 启用调色板资源（文本像素图里的 palette 块）：把它的颜色写进调色板的对应索引，之后的绘制都用新颜色。 */
void gw_use_palette(gw_handle palette);

/* ---- 输入（GW_BUTTON_* 位掩码） ---- */

static inline uint32_t gw_held(void) { return gw->input->held(); }
static inline uint32_t gw_pressed(void) { return gw->input->pressed(); }
static inline uint32_t gw_released(void) { return gw->input->released(); }
/* 震动（ABI 2.12）：强度 0–255，震 frames 帧（最多 GW_RUMBLE_MAX_FRAMES）。撞击、爆炸、受伤时短震一下：
 * gw_rumble(200, 8)；轻的 gw_rumble(90, 4)。没有马达的设备上什么都不做。 */
static inline void gw_rumble(uint32_t strength, uint32_t frames)
{
    if (GW_HAS(gw->input, rumble)) {
        gw->input->rumble(strength, frames);
    }
}

/* 席位的按键（ABI 2.13）：对局里每个席位一份，单机时 0 号席位就是本机。游戏逻辑全部按席位读，CPU 席位由游戏的 AI 出键。 */
static inline uint32_t gw_seat_held(uint32_t seat)
{
    return GW_HAS(gw->input, seat_held) ? gw->input->seat_held(seat) : seat == 0 ? gw->input->held() : 0u;
}
static inline uint32_t gw_seat_pressed(uint32_t seat)
{
    return GW_HAS(gw->input, seat_pressed) ? gw->input->seat_pressed(seat) : seat == 0 ? gw->input->pressed() : 0u;
}
static inline uint32_t gw_seat_released(uint32_t seat)
{
    return GW_HAS(gw->input, seat_released) ? gw->input->seat_released(seat) : seat == 0 ? gw->input->released() : 0u;
}

/* ---- 声音 ---- */

static inline void gw_play_sfx(gw_handle sound, uint32_t channel, uint32_t volume)
{
    (void)gw->audio->play_sfx(sound, channel, volume);
}
static inline void gw_play_music(gw_handle music, uint32_t loop) { (void)gw->audio->play_music(music, loop); }
static inline void gw_stop_music(void) { gw->audio->stop_music(); }
/* 音乐的音量 0–255，和音效的音量分开调（音效的音量是 gw_play_sfx 的参数）。 */
static inline void gw_set_music_volume(uint32_t volume) { gw->audio->set_music_volume(volume); }

/* 以某个音高播放：pitch 是 16.16 的播放速度，GW_FX_ONE 原速，GW_FX(2) 高一个八度，GW_FX(0.5) 低一个八度。
 * 同一个音效换着音高播，就不用为每个音高各做一份素材（连击越来越高的提示音）。 */
static inline void gw_play_sfx_pitch(gw_handle sound, uint32_t channel, uint32_t volume, gw_fixed pitch)
{
    gw_sfx s = {sizeof(gw_sfx), channel, volume, pitch, 0, 0, 0};
    (void)gw->audio->play_sfx_ex(sound, &s);
}
/* 不指定声道：系统挑一路空着的；都占着时挤掉最早开始的。返回用的声道，没播成返回 -1。 */
static inline int32_t gw_play_sfx_auto(gw_handle sound, uint32_t volume)
{
    gw_sfx s = {sizeof(gw_sfx), GW_CHANNEL_AUTO, volume, 0, 0, 0, 0};
    return gw->audio->play_sfx_ex(sound, &s);
}
/* 循环播放一个音效，直到 gw_stop_sfx(channel)；之后可以用 gw_set_sfx 改它的音量和音高（引擎声、警报）。 */
static inline void gw_loop_sfx(gw_handle sound, uint32_t channel, uint32_t volume)
{
    gw_sfx s = {sizeof(gw_sfx), channel, volume, 0, 0, GW_SOUND_LOOP, 0};
    (void)gw->audio->play_sfx_ex(sound, &s);
}
static inline void gw_stop_sfx(uint32_t channel) { gw->audio->stop_sfx(channel); }
/* 改一路正在播的音效的音量和音高（pitch 为 0 时不改音高）。 */
static inline void gw_set_sfx(uint32_t channel, uint32_t volume, gw_fixed pitch) { gw->audio->set_sfx(channel, volume, pitch); }
/* 这一路是不是还在播（按命令和帧数推算，回放时结果相同，可以用在逻辑里）。 */
static inline uint32_t gw_sfx_playing(uint32_t channel) { return gw->audio->sfx_playing(channel); }
/* 完整的参数：gw_sfx s = {sizeof(gw_sfx), channel, volume, pitch, pan, flags, priority}; 见 gw_api.h 的 gw_sfx。 */
static inline int32_t gw_play_sfx_ex(gw_handle sound, const gw_sfx *sfx) { return gw->audio->play_sfx_ex(sound, sfx); }

/* 暂停和继续音乐（游戏自己的暂停界面用；系统菜单打开时系统自己会停）。 */
static inline void gw_pause_music(void) { gw->audio->pause_music(1); }
static inline void gw_resume_music(void) { gw->audio->pause_music(0); }
/* 音乐播到的位置（毫秒）；没有音乐时是 0。让画面跟着节拍动：beat = gw_music_position() * bpm / 60000。 */
static inline uint32_t gw_music_position(void) { return gw->audio->music_position(); }
static inline uint32_t gw_music_playing(void) { return gw->audio->music_playing(); }
/* 在 frames 帧里把音乐的音量渐变到 volume。淡出：gw_fade_music(0, 30)。 */
static inline void gw_fade_music(uint32_t volume, uint32_t frames) { gw->audio->fade_music(volume, frames); }
/* 播放音乐并在 fade_frames 帧里淡入（0 是不淡入）；loop 非 0 时循环。 */
static inline void gw_play_music_fade(gw_handle music, uint32_t loop, uint32_t fade_frames)
{
    gw_music m = {sizeof(gw_music), loop ? GW_SOUND_LOOP : 0u, 0, fade_frames};
    (void)gw->audio->play_music_ex(music, &m);
}
/* 从 start_ms 毫秒处开始播放音乐（换到“危险版”时接着原来的位置：gw_play_music_at(next, 1, gw_music_position())）。 */
static inline void gw_play_music_at(gw_handle music, uint32_t loop, uint32_t start_ms)
{
    gw_music m = {sizeof(gw_music), loop ? GW_SOUND_LOOP : 0u, start_ms, 0};
    (void)gw->audio->play_music_ex(music, &m);
}

/* ---- 时间和随机数 ---- */

/* 从 game_init 开始的帧数。 */
static inline uint32_t gw_frame(void) { return gw->time->frame(); }
/* 系统 RNG，种子由系统给出并记录，回放时可以复现。 */
static inline uint32_t gw_random(void) { return gw->time->random(); }
/* 0..n-1 之间均匀分布的整数。 */
static inline uint32_t gw_random_below(uint32_t n) { return (uint32_t)(((uint64_t)gw_random() * n) >> 32); }

/* ---- 存档：slot 0–3，系统负责断电保护 ---- */

static inline int32_t gw_save(uint32_t slot, const void *data, uint32_t len)
{
    return gw->storage->save(slot, data, len);
}
static inline int32_t gw_load(uint32_t slot, void *data, uint32_t len)
{
    return gw->storage->load(slot, data, len);
}

/* ---- 纪录：个人最佳、要追的线和成就（ABI 2.8，见 gw_api.h 的 gw_records_api 和 docs/records.md） ----
 * 旧系统没有这张表时，上报和解锁什么也不做，也没有线。 */

static inline int gw_records_ok(void) { return GW_HAS(gw, records) && gw->records != 0; }
/* 一局开始：这一局玩的是 records.modes 里的第几个模式。 */
static inline void gw_record_begin(uint32_t mode)
{
    if (gw_records_ok()) {
        gw->records->begin(mode);
    }
}
/* 一局结束，上报成绩。返回 GW_RECORD_* 的位（GW_RECORD_NEW_BEST），不收时返回 -1。 */
static inline int32_t gw_record_submit(uint32_t mode, int32_t score)
{
    return gw_records_ok() ? gw->records->submit(mode, score) : -1;
}
/* 这个模式的线（个人最佳、要追的），写进 out，返回条数。 */
static inline uint32_t gw_record_lines(uint32_t mode, gw_record_line *out, uint32_t max)
{
    return gw_records_ok() ? gw->records->lines(mode, out, max) : 0;
}
/* 解锁 records.achievements 里的第几个成就：这次解锁返回 1，已经解锁过返回 0。 */
static inline int32_t gw_unlock(uint32_t achievement)
{
    return gw_records_ok() ? gw->records->unlock(achievement) : -1;
}
static inline int gw_unlocked(uint32_t achievement)
{
    return gw_records_ok() && gw->records->unlocked(achievement) == 1;
}
/* 每日一局的种子（ABI 2.11）：今天（UTC）是 1970-01-01 起的第几天；不知道日期、旧系统时返回 0，这时不提供每日一局。 */
static inline uint32_t gw_record_today(void)
{
    return gw_records_ok() && GW_HAS(gw->records, today) ? gw->records->today() : 0u;
}

/* ---- 对局（ABI 2.13，见 gw_api.h 的 gw_match_api 和 docs/netplay.md） ----
 * 旧系统没有这张表时没有对局：gw_match_info 返回 0，其余什么也不做。 */

static inline int gw_match_ok(void) { return GW_HAS(gw, match) && gw->match != 0; }
/* 这是一局对局时填好 m 并返回 1；单机返回 0。 */
static inline int gw_match_info(gw_match *m)
{
    m->size = sizeof(*m);
    return gw_match_ok() && gw->match->info(m) != 0;
}
/* 一局结束：每队的名次，合作模式另报通关与否和分数。只认第一次。 */
static inline void gw_match_end(const gw_match_result *r)
{
    if (gw_match_ok()) {
        gw->match->end(r);
    }
}
/* 单机时写下带进对局的数据（最多 GW_SEAT_DATA 字节）。 */
static inline int32_t gw_seat_data_set(const void *data, uint32_t len)
{
    return gw_match_ok() ? gw->match->set_seat_data(data, len) : -1;
}
/* 在 UPDATE 末尾交出参与逻辑的状态（不放指针，整块先清零再赋值），各端比对哈希。 */
static inline void gw_match_check(const void *state, uint32_t len)
{
    if (gw_match_ok()) {
        gw->match->check(state, len);
    }
}
/* 开始菜单里的“在线对战”（ABI 2.15）：现在能不能在线是 gw_online()（GW_ONLINE_*，在 gw_info 后面），这里请系统为第 mode 个联网模式找人（接下了返回 0，
 * 游戏随后会被要求退出；打完系统再启动它）。旧系统上 gw_online() 是 GW_ONLINE_NONE，gw_match_online 返回 -1。 */
static inline int32_t gw_match_online(uint32_t mode)
{
    return gw_match_ok() && gw->match->size >= 24u ? gw->match->online(mode) : -1;
}

/* 像素头像（ABI 2.9）：ABXYS 账号的头像种子（gw_record_line.avatar）画出的 8×8 小怪物，和网站上的一样。pix 的每个值是 colors 的下标：
 * 0 背景、1 身体、2 暗面、3 眼睛。网站四周还留一格背景（10×10），游戏可以照着画。纯计算，不用系统。 */
void gw_avatar(uint32_t seed, uint8_t pix[64], gw_color colors[4]);

/* ---- 设备能力 ----
 * 查询结果只能用来决定画什么、播什么（粒子多少、效果繁简），不得影响游戏逻辑：
 * gw test 会在每个平台上各运行一遍测试脚本，导出的状态不同就失败。 */

#define GW_EFFECTS_BASIC    1u /* G&W 这类 MCU 掌机 */
#define GW_EFFECTS_ENHANCED 2u /* Linux 掌机 */

/* 按编号（GW_INFO_*）查询设备的一项能力；系统不认识这个编号时返回 0。 */
static inline uint32_t gw_info(uint32_t key) { return GW_HAS(gw->sys, info) ? gw->sys->info(key) : 0; }
/* 效果等级，至少是 GW_EFFECTS_BASIC。用“不低于”判断：if (gw_effects() >= GW_EFFECTS_ENHANCED) { 多画一些 }。 */
static inline uint32_t gw_effects(void)
{
    uint32_t level = gw_info(GW_INFO_EFFECTS);
    return level != 0 ? level : GW_EFFECTS_BASIC;
}
/* 是不是正在录宣传视频。是的话，演示模式不画“DEMO”“按任意键开始”之类的提示：if (!gw_recording()) { 画提示 }。 */
static inline int gw_recording(void) { return gw_info(GW_INFO_RECORDING) != 0; }
/* 现在能不能在线对战（GW_ONLINE_*，ABI 2.15）：开始菜单的“在线对战”按它决定能不能选、不能时写原因。 */
static inline uint32_t gw_online(void) { return gw_info(GW_INFO_ONLINE); }

/* ---- 调试和测试 ---- */

static inline void gw_log(const char *text) { gw->debug->log(text); }
void gw_logf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* 导出一个整数给自动化测试读取（gw test 的 expect 命令）。key 不超过 31 字节，最多 256 个键。 */
static inline void gw_export_int(const char *key, int32_t value)
{
    gw->debug->export_state(key, &value, sizeof(value));
}

GW_EXTERN_C_END

/* 工具库：建在上面这些接口之上的现成做法，源码编进游戏，用到的才进游戏包。 */
#include "kit/anim.h"
#include "kit/camera.h"
#include "kit/collide.h"
#include "kit/fx.h"
#include "kit/input.h"
#include "kit/light.h"
#include "kit/map.h"
#include "kit/move.h"
#include "kit/save.h"
#include "kit/scene.h"
#include "kit/text.h"
#include "kit/ui.h"

#endif
