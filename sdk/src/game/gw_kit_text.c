/* 工具库·文字排版（见 gw/kit/text.h）。宽度都向系统量（gw_text_width），所以等宽字体、变宽字体和 UTF-8 都对。 */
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
    /* 只读资源的文件头：图像（GWIM、GWIP）的一帧高在第 6、7 字节，点阵字体（GWFN）的行高在第 4、5 字节，
     * 平滑字（GWT2）的行高在第 6、7 字节（字体的 hhea 换算的逻辑像素，比字号大） */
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

/* 取 s 的前 n 个字节（不会切断 UTF-8 的字符：调用者给的都是字符边界）分段交给 f；每段至多 64 字节。 */
#define CHUNK 64u
static uint32_t chunk_len(const char *s, uint32_t n)
{
    uint32_t k = n < CHUNK ? n : CHUNK;
    while (k < n && k > 0 && ((uint8_t)s[k] & 0xC0u) == 0x80u) {
        k--; /* 不把一个多字节字符切成两段 */
    }
    return k;
}

/* s 的前 n 个字节画出来有多宽。 */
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

/* 写一行里的前 n 个字节（不含换行），按 align 相对 x 对齐。 */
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

/* 从 *s 解出一个 UTF-8 字符的码位（不合法的字节当作一个字符）。只用来判断能不能在这里断行。 */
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

/* 中日韩的文字和标点：字与字之间可以断行。 */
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

/* 避头尾：不放在行首的标点（逗号、句号、问号、右括号、省略号……）和不放在行尾的标点（左括号、左引号）。 */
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

/* a 和 b 之间能不能断行（空格另算）：有一个是中日韩的字，而且 b 不是不放在行首的、a 不是不放在行尾的。 */
static int can_break(uint32_t a, uint32_t b)
{
    return (cjk(a) || cjk(b)) && a != ' ' && b != ' ' && !no_end(a) && !no_start(b);
}

/* 自动换行：draw 非 0 时画，返回总高度。在空格处断行（空格不带到下一行），中日韩的字与字之间也能断，但守避头尾：
 * 放不下的是逗号、句号这类标点时，连同它前面的字一起挪到下一行，不悬挂在栏外；左括号、左引号也跟着后面的字走。
 * 找不到能断的地方（一个词比一行还长）时在放不下的地方断。 */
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
            int breakable = p > text && can_break(prev, c); /* 能断在 c 前面 */
            if (p > text && measure(font, text, (uint32_t)(q - text)) > w) {
                /* 放不下这个字符：空格就在这里断并吃掉空格；能断在它前面就断；否则退回上一个能断的地方 */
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
            end--; /* 行尾的空格不参与对齐 */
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
