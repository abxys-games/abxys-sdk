/* Kit: text layout (see gw/kit/text.h). Widths are always measured by the system (gw_text_width), so fixed-width
 * fonts, proportional fonts and UTF-8 all come out right. */
#include "gw/gw.h"

#include <stdarg.h>
#include <stdio.h>

int32_t gw_font_height(gw_handle font)
{
    if (font == 0) {
        return GW_FONT_HEIGHT;
    }
    if (font == GW_FONT_LARGE) {
        return GW_FONT_LARGE_HEIGHT;
    }
    /* Read only the header of the asset. For images (GWIM, GWIP) the height of a frame is in bytes 6 and 7; for
     * bitmap fonts (GWFN) the line height is in bytes 4 and 5; for smooth text (GWT2) the line height is in bytes 6
     * and 7 (logical pixels computed from the font's hhea, larger than the font size) */
    uint8_t h[8];
    if (gw->assets->read(font, 0, h, sizeof(h)) == (int32_t)sizeof(h) && h[0] == 'G' && h[1] == 'W') {
        if ((h[2] == 'I' && (h[3] == 'M' || h[3] == 'P')) || (h[2] == 'T' && h[3] == '2')) {
            return (int32_t)h[6] | (int32_t)h[7] << 8;
        }
        if (h[2] == 'F' && h[3] == 'N') {
            return (int32_t)h[4] | (int32_t)h[5] << 8;
        }
    }
    return GW_FONT_HEIGHT;
}

/* Text is processed in pieces of at most 64 bytes. Returns the length of the next piece of the first n bytes of s,
 * without cutting a UTF-8 character (n itself is always at a character boundary). */
#define CHUNK 64u
static uint32_t chunk_len(const char *s, uint32_t n)
{
    uint32_t k = n < CHUNK ? n : CHUNK;
    while (k < n && k > 0 && ((uint8_t)s[k] & 0xC0u) == 0x80u) {
        k--; /* do not split a multi-byte character into two pieces */
    }
    return k;
}

/* How wide the first n bytes of s are when drawn. */
static int32_t measure(gw_handle font, const char *s, uint32_t n)
{
    char buf[CHUNK + 1];
    int32_t w = 0;
    while (n > 0) {
        uint32_t k = chunk_len(s, n);
        for (uint32_t i = 0; i < k; i++) {
            buf[i] = s[i];
        }
        buf[k] = '\0';
        w += gw_text_width(font, buf);
        s += k;
        n -= k;
    }
    return w;
}

/* Draws the first n bytes of a line (without the newline), aligned relative to x by align. */
static void draw_line(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *s, uint32_t n, gw_color color)
{
    if (align != GW_ALIGN_LEFT) {
        int32_t w = measure(font, s, n);
        x -= align == GW_ALIGN_CENTER ? w / 2 : w;
    }
    char buf[CHUNK + 1];
    while (n > 0) {
        uint32_t k = chunk_len(s, n);
        for (uint32_t i = 0; i < k; i++) {
            buf[i] = s[i];
        }
        buf[k] = '\0';
        gw->gfx->draw_text(font, x, y, buf, color);
        x += gw_text_width(font, buf);
        s += k;
        n -= k;
    }
}

void gw_text_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color)
{
    if (text == NULL) {
        return;
    }
    int32_t height = gw_font_height(font);
    for (;;) {
        uint32_t n = 0;
        while (text[n] != '\0' && text[n] != '\n') {
            n++;
        }
        draw_line(font, x, y, align, text, n, color);
        if (text[n] == '\0') {
            return;
        }
        text += n + 1;
        y += height;
    }
}

void gw_textf_aligned(gw_handle font, int32_t x, int32_t y, uint32_t align, gw_color color, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gw_text_aligned(font, x, y, align, buf, color);
}

void gw_text_shadow(gw_handle font, int32_t x, int32_t y, uint32_t align, const char *text, gw_color color, gw_color shadow)
{
    gw_text_aligned(font, x + 1, y + 1, align, text, shadow);
    gw_text_aligned(font, x, y, align, text, color);
}

/* Decodes the code point of one UTF-8 character from *s (an invalid byte counts as one character). Only used to
 * decide whether a line can break here. */
static uint32_t next_code(const char **s)
{
    const uint8_t *p = (const uint8_t *)*s;
    uint32_t c = p[0], n = c < 0x80u ? 0u : (c & 0xE0u) == 0xC0u ? 1u : (c & 0xF0u) == 0xE0u ? 2u : (c & 0xF8u) == 0xF0u ? 3u : 0u;
    c = n == 0 ? c : n == 1 ? (c & 0x1Fu) : n == 2 ? (c & 0x0Fu) : (c & 0x07u);
    uint32_t i = 1;
    for (; i <= n && (p[i] & 0xC0u) == 0x80u; i++) {
        c = c << 6 | (p[i] & 0x3Fu);
    }
    *s += i <= n ? 1u : 1u + n;
    return i <= n ? 0xFFFDu : c;
}

/* CJK characters and punctuation: a line can break between any two of them. */
static int cjk(uint32_t c)
{
    return c >= 0x2E80u && c < 0xA000u ? 1 : c >= 0xF900u && c < 0xFB00u ? 1 : c >= 0xFF00u && c < 0xFFF0u;
}

static int in_list(uint32_t c, const uint16_t *list, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        if (list[i] == c) {
            return 1;
        }
    }
    return 0;
}

/* Line-break rules: punctuation that must not start a line (comma, period, question mark, closing brackets, ellipsis,
 * ...) and punctuation that must not end one (opening brackets and quotes). */
static int no_start(uint32_t c)
{
    static const uint16_t list[] = {',',    '.',    '!',    '?',    ';',    ':',    ')',    ']',    '}',    '%',    0x2019u,
                                    0x201Du, 0x2014u, 0x2026u, 0x00B7u, 0x3001u, 0x3002u, 0x3009u, 0x300Bu, 0x300Du, 0x300Fu,
                                    0x3011u, 0x3015u, 0x3017u, 0x301Fu, 0x30FCu, 0x30FBu, 0xFF01u, 0xFF05u, 0xFF09u, 0xFF0Cu,
                                    0xFF0Eu, 0xFF1Au, 0xFF1Bu, 0xFF1Fu, 0xFF3Du, 0xFF5Du, 0xFF5Eu};
    return in_list(c, list, sizeof(list) / sizeof(list[0]));
}

static int no_end(uint32_t c)
{
    static const uint16_t list[] = {'(',     '[',     '{',     0x2018u, 0x201Cu, 0x3008u, 0x300Au, 0x300Cu,
                                    0x300Eu, 0x3010u, 0x3014u, 0x3016u, 0x301Du, 0xFF08u, 0xFF3Bu, 0xFF5Bu};
    return in_list(c, list, sizeof(list) / sizeof(list[0]));
}

/* Whether a line can break between a and b (spaces are handled separately): one of them is CJK, b may start a
 * line and a may end one. */
static int can_break(uint32_t a, uint32_t b)
{
    return (cjk(a) || cjk(b)) && a != ' ' && b != ' ' && !no_end(a) && !no_start(b);
}

/* Word wrap: draws when draw is non-zero; returns the total height. Lines break at spaces (the space is not carried
 * to the next line) and also between CJK characters, following the line-break rules: when punctuation such as a comma
 * or period does not fit, it moves to the next line together with the character before it instead of hanging outside
 * the column, and opening brackets and quotes go with the character after them.
 * When there is no place to break (a word longer than the line), it breaks where the text stops fitting. */
static int32_t layout(gw_handle font, int32_t x, int32_t y, int32_t w, uint32_t align, const char *text, gw_color color, int draw)
{
    if (text == NULL) {
        return 0;
    }
    int32_t height = gw_font_height(font), used = 0;
    int32_t ax = align == GW_ALIGN_CENTER ? x + w / 2 : align == GW_ALIGN_RIGHT ? x + w : x;
    while (*text != '\0') {
        const char *p = text, *end = NULL, *next = NULL, *ok_end = NULL, *ok_next = NULL;
        uint32_t prev = 0;
        for (;;) {
            if (*p == '\0' || *p == '\n') {
                end = p;
                next = *p == '\n' ? p + 1 : p;
                break;
            }
            const char *q = p;
            uint32_t c = next_code(&q);
            int breakable = p > text && can_break(prev, c); /* can break before c */
            if (p > text && measure(font, text, (uint32_t)(q - text)) > w) {
                /* This character does not fit: a space breaks here and is dropped; break before it if allowed;
                 * otherwise go back to the last place where a break was allowed */
                if (c == ' ') {
                    end = p, next = q;
                } else if (breakable) {
                    end = p, next = p;
                } else if (ok_end != NULL) {
                    end = ok_end, next = ok_next;
                } else {
                    end = p, next = p;
                }
                break;
            }
            if (c == ' ') {
                ok_end = p, ok_next = q;
            } else if (breakable) {
                ok_end = p, ok_next = p;
            }
            prev = c;
            p = q;
        }
        while (end > text && end[-1] == ' ') {
            end--; /* spaces at the end of a line do not count for alignment */
        }
        if (draw) {
            draw_line(font, ax, y + used, align, text, (uint32_t)(end - text), color);
        }
        used += height;
        text = next;
    }
    return used;
}

int32_t gw_text_box(gw_handle font, int32_t x, int32_t y, int32_t w, uint32_t align, const char *text, gw_color color)
{
    return layout(font, x, y, w, align, text, color, 1);
}

int32_t gw_text_box_height(gw_handle font, int32_t w, const char *text)
{
    return layout(font, 0, 0, w, GW_ALIGN_LEFT, text, 0, 0);
}

char *gw_format_int(char *buf, int32_t value, uint32_t min_digits, char pad)
{
    char digits[11];
    uint32_t n = 0, v = value < 0 ? 0u - (uint32_t)value : (uint32_t)value;
    do {
        digits[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v != 0);
    if (min_digits > 10) {
        min_digits = 10;
    }
    char *p = buf;
    if (value < 0) {
        *p++ = '-';
    }
    for (uint32_t i = n; i < min_digits; i++) {
        *p++ = pad;
    }
    while (n > 0) {
        *p++ = digits[--n];
    }
    *p = '\0';
    return buf;
}

char *gw_format_time(char *buf, uint32_t frames, uint32_t fps, int centis)
{
    if (fps == 0) {
        fps = 60;
    }
    uint32_t seconds = frames / fps, rest = frames % fps;
    char *p = buf;
    gw_format_int(p, (int32_t)(seconds / 60u > 99999u ? 99999u : seconds / 60u), 1, '0');
    while (*p != '\0') {
        p++;
    }
    *p++ = ':';
    gw_format_int(p, (int32_t)(seconds % 60u), 2, '0');
    p += 2;
    if (centis) {
        *p++ = '.';
        gw_format_int(p, (int32_t)(rest * 100u / fps), 2, '0');
    }
    return buf;
}
