/* SDK 提供的 ABI 入口：把系统事件转成 game_* 回调。编译进每个游戏。 */
#include "gw/gw.h"

#include <stdarg.h>
#include <stdio.h>

const gw_api *gw;

__attribute__((weak)) void game_event(gw_event ev, uint32_t arg)
{
    (void)ev;
    (void)arg;
}

int32_t gw_main(const gw_api *api, gw_event ev, uint32_t arg)
{
    switch (ev) {
    case GW_EVENT_INIT:
        if (api == NULL || api->abi_major != GW_ABI_MAJOR) {
            return -1;
        }
        gw = api;
        game_init();
        break;
    case GW_EVENT_UPDATE:
        if (gw->input != NULL) {
            gw_input_feed(gw->input->held()); /* 工具库的按键状态（gw/kit/input.h）每帧推进一次 */
        }
        game_update();
        break;
    case GW_EVENT_RENDER:
        game_render();
        break;
    default:
        game_event(ev, arg);
        break;
    }
    return 0;
}

void gw_use_palette(gw_handle palette)
{
    uint8_t h[8];
    gw_color colors[256];
    if (gw->assets->read(palette, 0, h, sizeof(h)) != (int32_t)sizeof(h) || h[0] != 'G' || h[1] != 'W' ||
        h[2] != 'P' || h[3] != 'L') {
        gw_log("gw_use_palette: not a palette asset");
        return;
    }
    uint32_t first = (uint32_t)h[4] | (uint32_t)h[5] << 8, count = (uint32_t)h[6] | (uint32_t)h[7] << 8;
    if (count > 256 || gw->assets->read(palette, sizeof(h), colors, count * 4u) != (int32_t)(count * 4u)) {
        gw_log("gw_use_palette: truncated palette");
        return;
    }
    gw->gfx->set_palette(colors, first, count);
}

void gw_textf(int32_t x, int32_t y, gw_color c, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gw_text(x, y, buf, c);
}

void gw_textf_font(gw_handle font, int32_t x, int32_t y, gw_color c, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gw_text_font(font, x, y, buf, c);
}

int32_t gw_text_width(gw_handle font, const char *text)
{
    if (GW_HAS(gw->gfx, text_width)) {
        return gw->gfx->text_width(font, text); /* ABI 1.1：系统按字体的种类量（变宽字体、UTF-8） */
    }
    int32_t advance = GW_FONT_WIDTH;
    /* ABI 1.0 的系统：只有等宽字体。只读文件头，不把图像读进内存：宽度在第 4、5 字节。 */
    uint8_t h[12];
    if (font != 0 && gw->assets->read(font, 0, h, sizeof(h)) == (int32_t)sizeof(h) && h[0] == 'G' && h[1] == 'W' &&
        h[2] == 'I' && (h[3] == 'M' || h[3] == 'P')) {
        advance = (int32_t)h[4] | (int32_t)h[5] << 8;
    }
    int32_t widest = 0, n = 0;
    for (; text != NULL && *text != '\0'; text++) {
        n = *text == '\n' ? 0 : n + 1;
        if (n * advance > widest) {
            widest = n * advance;
        }
    }
    return widest;
}

void gw_logf(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gw_log(buf);
}
