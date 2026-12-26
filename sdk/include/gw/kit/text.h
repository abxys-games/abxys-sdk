/* 工具库·文字排版：对齐、自动换行、阴影和数字格式。font 为 0 时用系统字体，否则是当字体用的图像资源。 */
#ifndef GW_KIT_TEXT_H
#define GW_KIT_TEXT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

#define GW_ALIGN_LEFT   0u /* x 是文字的左端 */
#define GW_ALIGN_CENTER 1u /* x 是文字的中点 */
#define GW_ALIGN_RIGHT  2u /* x 是文字的右端 */

/* 一行文字的高度：系统字体是 8，图像字体是一帧的高度，点阵字体和平滑字是字体的行高（平滑字按 hhea 换算，比字号大）。 */
int32_t gw_font_height(gw_handle font);
/* 按 align 对齐写字；有 '\n' 时每一行各自对齐。居中：gw_text_aligned(0, 160, 100, GW_ALIGN_CENTER, "GAME OVER", GW_RED)。 */
void gw_text_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color);
/* 同上，按 printf 格式，结果最长 127 个字符。 */
void gw_textf_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, gw_color color, const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));
/* 带阴影：先在右下 1 像素处用 shadow 写一遍，再用 color 写。压在复杂背景上的字用它。 */
void gw_text_shadow(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color, gw_color shadow);
/* 在宽 w 的栏里自动换行：在空格处断行，中日韩的字与字之间也能断，一个词比一行还长时在词中间断；'\n' 强制换行。
 * 守避头尾：逗号、句号、问号、右括号这类标点不放在行首（放不下时连同前面的字挪到下一行），左括号、左引号不放在行尾。
 * (x, y) 是栏的左上角，每行按 align 在栏里对齐。返回写了多高（像素）。对话框、说明文字。 */
int32_t gw_text_box(gw_handle font, int32_t x, int32_t y, int32_t w, uint32_t align, const char *text, gw_color color);
/* gw_text_box 会写多高，不画。用来先画底框。 */
int32_t gw_text_box_height(gw_handle font, int32_t w, const char *text);

/* 把整数写成十进制：至少 min_digits 位，不够时前面补 pad（'0' 或 ' '）。buf 至少 12 字节，返回 buf。
 * 不经过 printf，游戏包更小。 */
char *gw_format_int(char *buf, int32_t value, uint32_t min_digits, char pad);
/* 把帧数写成时间 m:ss.cc（centis 为 0 时是 m:ss）；fps 是游戏的帧率。buf 至少 16 字节，返回 buf。 */
char *gw_format_time(char *buf, uint32_t frames, uint32_t fps, int centis);

GW_EXTERN_C_END

#endif
