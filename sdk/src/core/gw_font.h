/* 系统内置字体。 */
#ifndef GW_FONT_H
#define GW_FONT_H

#include <stdint.h>

#define GW_FONT_FIRST  32
#define GW_FONT_GLYPHS 95

extern const uint8_t gw_font5x7[GW_FONT_GLYPHS][7];
/* 大号字体（GW_FONT_LARGE）：5×7 的字形按 Scale2x 平滑放大成 10×14，放在 12×16 的格子里；每行 bit9..bit0 从左到右。
 * 由 tools/font2x.py 生成（gw_font2x.c）。 */
extern const uint16_t gw_font10x14[GW_FONT_GLYPHS][14];

#endif
