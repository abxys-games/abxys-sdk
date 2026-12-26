/* 空白模板：用方向键在场地里移动一个小人。从这里开始写你的游戏。 */
#include <gw/gw.h>

#include "assets.h" /* gw 根据 assets/ 生成：ASSET_名字 是资源的句柄 */
#include "game.h"

static int32_t x = 112, y = 112; /* 场地里的位置 */

void move_player(int32_t *px, int32_t *py, uint32_t held)
{
    if (held & GW_BUTTON_LEFT) *px -= 2;
    if (held & GW_BUTTON_RIGHT) *px += 2;
    if (held & GW_BUTTON_UP) *py -= 2;
    if (held & GW_BUTTON_DOWN) *py += 2;
    /* 不让小人走出场地。 */
    if (*px < 0) *px = 0;
    if (*px > FIELD_W - PLAYER_SIZE) *px = FIELD_W - PLAYER_SIZE;
    if (*py < 0) *py = 0;
    if (*py > FIELD_H - PLAYER_SIZE) *py = FIELD_H - PLAYER_SIZE;
}

void game_init(void)
{
    gw_preload_all(ASSET_COUNT); /* 现在就把字体和音效读进内存，免得第一次用到的那一帧去读存储卡 */
}

void game_update(void)
{
    move_player(&x, &y, gw_held());
    gw_export_int("x", x);
    gw_export_int("y", y);
}

/* 画面用形状（gw_fill_shape）和平滑字画，不用像素图和点阵字：高清和原生是现代风格（见 AGENTS.md 的“高清和原生”）。
 * 像素和高清一层按逻辑坐标画（像素一层 1 倍，高清一层系统按屏幕的物理像素画）；原生模式下画布高 480，
 * 是逻辑高度 240 的 2 倍，所以坐标、大小都乘 k = 2，字换成按 480 行做的 ASSET_UI_NATIVE。
 * 画面的宽度随屏幕的比例变（gw_width()），场地在中间，两边是多出来的背景。大块的面用 gw_fill_rect，最便宜。 */
void game_render(void)
{
    int native = gw_screen_mode() == GW_SCREEN_NATIVE;
    int32_t k = native ? 2 : 1;
    gw_handle font = native ? ASSET_UI_NATIVE : ASSET_UI;
    int32_t ox = ((int32_t)gw_width() - FIELD_W * k) / 2;
    gw_clear(GW_RGB(0x0E, 0x14, 0x1F));
    gw_fill_rect(ox, 0, FIELD_W * k, FIELD_H * k, GW_RGB(0x1B, 0x2A, 0x45));
    gw_text_draw d = gw_text_draw_new(gw_fx_from_int(ox + 8 * k), GW_FX(6) * k, GW_RGB(0xC8, 0xD4, 0xE6));
    gw_text_ex(font, "Use the arrow keys", &d);
    /* 小人：深褐的轮廓、暗的一面、亮的一面，三个圆叠出平涂的明暗，加两只眼睛。 */
    gw_fixed cx = gw_fx_from_int(ox + (x + PLAYER_SIZE / 2) * k), cy = gw_fx_from_int((y + PLAYER_SIZE / 2) * k);
    gw_color line = GW_RGB(0x3A, 0x22, 0x18);
    gw_shape body = gw_shape_circle(cx, cy, GW_FX(8) * k, line);
    gw_shape shade = gw_shape_circle(cx, cy, GW_FX(7) * k, GW_RGB(0xD9, 0x8A, 0x2B));
    gw_shape lit = gw_shape_circle(cx - GW_FX(1) * k, cy - GW_FX(1) * k, GW_FX(5.5) * k, GW_RGB(0xF7, 0xC0, 0x45));
    gw_fill_shape(&body);
    gw_fill_shape(&shade);
    gw_fill_shape(&lit);
    for (int side = -1; side <= 1; side += 2) {
        gw_shape eye = gw_shape_circle(cx + (side * GW_FX(2.5) - GW_FX(1)) * k, cy - GW_FX(1.5) * k, GW_FX(1.3) * k, line);
        gw_fill_shape(&eye);
    }
}
