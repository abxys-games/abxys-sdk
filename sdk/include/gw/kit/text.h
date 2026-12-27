/* Kit, text layout: alignment, automatic line breaks, shadows and number formats. If font is 0 the system font is used,
 * otherwise it is a font asset, or an image asset used as a font. */
#ifndef GW_KIT_TEXT_H
#define GW_KIT_TEXT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

#define GW_ALIGN_LEFT   0u /* x is the left end of the text */
#define GW_ALIGN_CENTER 1u /* x is the middle of the text */
#define GW_ALIGN_RIGHT  2u /* x is the right end of the text */

/* Height of one line of text: 8 for the system font (16 for GW_FONT_LARGE), the height of one frame for an image font,
 * and the line height of the font for bitmap fonts and smooth text (for smooth text it is computed from hhea and is
 * larger than the font size). */
int32_t gw_font_height(gw_handle font);
/* Draw text aligned by align; with '\n', each line is aligned separately. Centered: gw_text_aligned(0, 160, 100,
 * GW_ALIGN_CENTER, "GAME OVER", GW_RED). */
void gw_text_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color);
/* The same in printf format; the result is at most 127 characters long. */
void gw_textf_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, gw_color color, const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));
/* With a shadow: first drawn 1 pixel to the right and down in shadow, then in color. Use it for text on top of a busy
 * background. */
void gw_text_shadow(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color, gw_color shadow);
/* Wraps text in a column of width w: lines break at spaces, and also between Chinese, Japanese and Korean characters; a
 * word longer than a line is broken in the middle; '\n' forces a line break.
 * Punctuation follows the usual rules for line starts and ends: marks such as commas, periods, question marks and
 * closing brackets are not put at the start of a line (if one does not fit, it moves to the next line together with the
 * character before it), and opening brackets and opening quotation marks are not put at the end of a line.
 * (x, y) is the top left corner of the column, and each line is aligned in the column by align. Returns the height it
 * took (pixels). For dialog boxes and descriptions. */
int32_t gw_text_box(gw_handle font, int32_t x, int32_t y, int32_t w, uint32_t align, const char *text, gw_color color);
/* The height gw_text_box would take, without drawing. Use it to draw the box behind the text first. */
int32_t gw_text_box_height(gw_handle font, int32_t w, const char *text);

/* Write an integer in decimal with at least min_digits digits, filled at the front with pad ('0' or ' ') if there are
 * fewer. buf must have at least 12 bytes; returns buf.
 * Does not use printf, so the game package is smaller. */
char *gw_format_int(char *buf, int32_t value, uint32_t min_digits, char pad);
/* Write a number of frames as a time m:ss.cc (m:ss if centis is 0); fps is the frame rate of the game. buf must have at
 * least 16 bytes; returns buf. */
char *gw_format_time(char *buf, uint32_t frames, uint32_t fps, int centis);

GW_EXTERN_C_END

#endif
