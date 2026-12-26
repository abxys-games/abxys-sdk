/* 工具库·界面：面板、进度条和菜单。 */
#ifndef GW_KIT_UI_H
#define GW_KIT_UI_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* 面板：用 fill 填满，再用 border 描 1 像素的边。两者都按当前的混合方式画：先 gw_blend_alpha(160) 就是半透明的面板。 */
void gw_panel(int32_t x, int32_t y, int32_t w, int32_t h, gw_color fill, gw_color border);
/* 进度条：先用 back 画满，再用 fill 画 value / max 那么长（value 超出 0..max 时截断，max 不大于 0 时画空的）。血条、蓄力、加载。 */
void gw_bar(int32_t x, int32_t y, int32_t w, int32_t h, int32_t value, int32_t max, gw_color fill, gw_color back);

/* 竖排的菜单。先填 items、count 和位置，其余的 0 都有默认值；每帧 gw_menu_update 再 gw_menu_draw。
 *     static const char *const items[] = {"RESUME", "RESTART", "QUIT"};
 *     static gw_menu menu = {.items = items, .count = 3, .x = 160, .y = 100, .align = GW_ALIGN_CENTER};
 *     int32_t pick = gw_menu_update(&menu);   // game_update 里
 *     if (pick == 2) quit();
 *     gw_menu_draw(&menu);                    // game_render 里 */
typedef struct gw_menu {
    const char *const *items;
    uint32_t count;
    uint32_t cursor;      /* 光标所在的项 */
    int32_t x, y;         /* 第一项的位置：x 的含义由 align 决定，y 是第一行的上边 */
    uint32_t align;       /* GW_ALIGN_*（见 text.h） */
    gw_handle font;       /* 0 是系统字体 */
    int32_t line_height;  /* 行距；0 表示字体高度加 4 */
    int32_t cursor_width; /* 光标条的宽度；0 表示最长一项的宽度加 16 */
    gw_color color;       /* 没选中的项；0 表示浅灰 */
    gw_color selected;    /* 选中的项；0 表示白 */
    gw_color cursor_fill; /* 光标条的颜色；0 表示深蓝 */
    uint8_t no_wrap;      /* 非 0：光标到头不绕回去 */
    uint8_t moved;        /* gw_menu_update 写：这一帧光标动了（播移动的音效） */
} gw_menu;

#define GW_MENU_NONE   (-1) /* 这一帧没有选 */
#define GW_MENU_CANCEL (-2) /* 按了 B */

/* 读按键：上下移动光标（按住连发），A 或 START 返回选中的序号，B 返回 GW_MENU_CANCEL，否则 GW_MENU_NONE。 */
int32_t gw_menu_update(gw_menu *menu);
/* 画菜单：光标条和各项文字。 */
void gw_menu_draw(const gw_menu *menu);

GW_EXTERN_C_END

#endif
