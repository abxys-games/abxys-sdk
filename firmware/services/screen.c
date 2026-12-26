#include "services/screen.h"

#include "hal/hal.h"
#include "services/settings.h"
#include "gw/gwp.h"

#include <string.h>

static gwr_canvas canvas;      /* 经典档和系统的画布：320×240，RGB565 */
static gwr_canvas ui_canvas;   /* 密度 2 时界面的画布：屏幕的原生分辨率，画在后缓冲上 */
static gwr_canvas *active;     /* 正在显示的画布：经典档的，或者现代档的 */
static void *front, *back, *spare; /* spare：平台有第三块缓冲时三块轮转（hal_display_buffer），没有是 NULL */
static uint32_t dev_w, dev_h, dev_bpp; /* 屏幕的像素数和每像素的字节数 */
static int lit;

#if HAL_SCALED_SCREEN
/* 画布和屏幕不一样大或者像素格式不同时，画布单独一块，显示时放大 scale 倍、换成屏幕的格式画到帧缓冲的 (off_x, off_y) 处。
 * 一块缓冲按最大的现代档画面（427×240，32 位）准备，经典档也用它。scale 为 0 表示画布就是后缓冲。 */
#define LOGICAL_MAX (SCREEN_MODERN_MAX_W * SCREEN_H)
HAL_BULK_BSS static uint32_t logical[LOGICAL_MAX];
static gwr_canvas modern;      /* 现代档的画布：宽度由设备给出，高 240，32 位 */
static uint32_t scale, off_x, off_y;
/* 放大时一行先在内存里拼好，再整行复制 scale 次到帧缓冲：帧缓冲一般不经缓存，读它很慢（RG34XX 上约 200MB/s，
 * 原来从帧缓冲读上一行再复制，放大一屏要 10ms），逐像素零散地写也慢。放大后的一行放不下时放大倍数相应减小。 */
static uint32_t row_buf[2048];

/* 放大滤镜（docs/launcher.md 的“放大滤镜”）：每个放大块的最后一行（扫描线），或者最后一列和最后一行（液晶格）压暗，
 * 压暗的部分只在显示前算，不碰画布。块左上角的像素不变，unscale 照样取回原来的画面。 */
#define SCANLINE_SHADE 141u /* 压暗到 55% */
#define LCD_SHADE      200u /* 压暗到 78% */
static uint32_t shade_buf[2048]; /* 块的最后一行 */

static uint32_t shade(uint32_t v, uint32_t k)
{
    return (((v & 0xFF00FFu) * k >> 8) & 0xFF00FFu) | (((v & 0x00FF00u) * k >> 8) & 0x00FF00u);
}

/* row_buf 里是放大后的一行（n 个像素）：算出块的最后一行，液晶格再把每块的最后一列压暗。 */
static void shade_row(uint32_t filter, uint32_t n)
{
    uint32_t k = filter == SETTINGS_FILTER_LCD ? LCD_SHADE : SCANLINE_SHADE;
    for (uint32_t i = 0; i < n; i += scale) {
        uint32_t d = shade(row_buf[i], k);
        for (uint32_t j = 0; j < scale; j++) {
            shade_buf[i + j] = d;
        }
        if (filter == SETTINGS_FILTER_LCD) {
            row_buf[i + scale - 1u] = d;
        }
    }
}

/* 密度 2 时界面画在内存里的这块画布上，显示时整屏写进后缓冲，不从帧缓冲读回。原因：帧缓冲一般不经缓存，读一整屏很慢
 * （RG34XX 上约 7ms），原来每显示一次界面都要把前缓冲读回后缓冲，启动器每翻一页都付这个代价；内存里的画布一直是最近
 * 一次的画面，界面照样可以接着往上画。按较大的屏幕准备，只用到屏幕那么大的一块（Linux 上没碰过的页不占内存）；
 * 屏幕更大时退回原来的做法。 */
#define UI_COPY_MAX (1920u * 1200u)
HAL_BULK_BSS static uint32_t ui_copy[UI_COPY_MAX];
static int ui_in_ram;

/* 现代档游戏的画面模式（gw_api.h 的“画面模式”）：高清和原生模式的画面在 hd_pixels 里（物理像素，不超过屏幕那么大），
 * 显示时 1 倍居中；倍数大于 1 时原来的绘制先画进暂存区 stage（逻辑大小，最大是 16:9 的原生画布），倍数大于 1 的画布
 * 也共用它（一次只画一个目标）。一行最多 2048 个物理像素（row_buf）。 */
#define STAGE_MAX (GW_NATIVE_WIDTH_16_9 * GW_NATIVE_HEIGHT)
HAL_BULK_BSS static uint32_t hd_pixels[UI_COPY_MAX];
HAL_BULK_BSS static uint32_t stage[STAGE_MAX];
/* 高清模式的倍数 hd_num / hd_den：屏幕高 ÷ 240 和屏幕宽 ÷ 画面宽里小的那个，约成最简分数，可以是小数
 * （1080 行的屏是 9/2，docs/sdk-and-abi.md 的“高清的倍数可以是小数”）；不大于 1 时没有高清模式。 */
static uint32_t modern_w, hd_num = 1, hd_den = 1, screen_mode;
/* 原生模式（docs/sdk-and-abi.md 的“原生按屏幕比例排版”）：选上的那一档画布的宽（0 是这个游戏用不了原生）和画布放大到
 * 屏幕的倍数 nat_num / nat_den（不小于 1，可以是小数）。 */
static uint32_t native_w, nat_num = 1, nat_den = 1;
#define ROW_MAX (sizeof(row_buf) / sizeof(row_buf[0]))
/* 逻辑长度在倍数 n / d 下的物理像素数：round(v × n / d)，和 gwr_px 一样。 */
static uint32_t px(uint32_t v, uint32_t n, uint32_t d) { return (uint32_t)(((uint64_t)v * n * 2u + d) / (2u * d)); }
static uint32_t hd_px(uint32_t v) { return px(v, hd_num, hd_den); }

/* 约成最简分数。 */
static void reduce(uint32_t *n, uint32_t *d)
{
    uint32_t a = *n, b = *d;
    while (b != 0) {
        uint32_t t = a % b;
        a = b;
        b = t;
    }
    *n /= a;
    *d /= a;
}

/* 把 cw × ch 的画面等比放进屏幕的倍数 n / d（屏幕宽 ÷ cw 和屏幕高 ÷ ch 里小的那个），约成最简分数；
 * 小于 1、大于 6 或者放大后放不下（一行超过 row_buf、整屏超过 hd_pixels）时返回 0。 */
static int fit(uint32_t cw, uint32_t ch, uint32_t *n, uint32_t *d)
{
    if ((uint64_t)dev_h * cw <= (uint64_t)dev_w * ch) {
        *n = dev_h;
        *d = ch;
    } else {
        *n = dev_w;
        *d = cw;
    }
    reduce(n, d);
    uint32_t pw = px(cw, *n, *d), ph = px(ch, *n, *d);
    return *n >= *d && *n <= 6u * *d && pw <= ROW_MAX && pw <= dev_w && ph <= dev_h && (uint64_t)pw * ph <= UI_COPY_MAX;
}

/* 画面整块按最近的像素缩放到新的大小（换模式时保留原来的画面）。 */
static void resample(const uint32_t *src, uint32_t sw, uint32_t sh, uint32_t *dst, uint32_t dw, uint32_t dh)
{
    for (uint32_t y = 0; y < dh; y++) {
        const uint32_t *row = src + (uint64_t)y * sh / dh * sw;
        for (uint32_t x = 0; x < dw; x++) {
            dst[y * dw + x] = row[(uint64_t)x * sw / dw];
        }
    }
}

static uint32_t expand565(uint32_t v)
{
    uint32_t r = v >> 11, g = (v >> 5) & 63u, b = v & 31u;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

static uint32_t pack565(uint32_t c)
{
    return ((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu);
}

static void layout(void)
{
    uint32_t w = (uint32_t)active->width, h = (uint32_t)active->height;
    scale = dev_w / w < dev_h / h ? dev_w / w : dev_h / h;
    scale = scale * w * dev_bpp > sizeof(row_buf) ? (uint32_t)sizeof(row_buf) / (w * dev_bpp) : scale;
    off_x = (dev_w - w * scale) / 2u;
    off_y = (dev_h - h * scale) / 2u;
}

/* 放大的画面里屏幕第 y0 到 y1 行（不含 y1，都在画面里）写进 fb 的同样位置。 */
static void blit_rows(void *fb, uint32_t y0, uint32_t y1)
{
    uint32_t w = (uint32_t)active->width, bytes = w * scale * dev_bpp;
    /* 放大滤镜只加在整数放大的像素层上：经典档，或者现代档的 Pixel 模式（高清、原生模式按 1 倍贴，不加） */
    int pixel_layer = active == &canvas || (active == &modern && screen_mode == GW_SCREEN_PIXEL);
    uint32_t filter = pixel_layer && dev_bpp == 4u && scale >= 2u ? settings_filter() : SETTINGS_FILTER_SHARP;
    for (uint32_t y = (y0 - off_y) / scale; off_y + y * scale < y1; y++) {
        const uint32_t *s32 = (const uint32_t *)active->pixels + y * w;
        const uint16_t *s16 = (const uint16_t *)active->pixels + y * w;
        if (dev_bpp == 4u) {
            uint32_t *o = row_buf;
            for (uint32_t x = 0; x < w; x++) {
                uint32_t v = active->bpp == 4u ? s32[x] : expand565(s16[x]);
                for (uint32_t k = 0; k < scale; k++) {
                    *o++ = v;
                }
            }
            if (filter != SETTINGS_FILTER_SHARP) {
                shade_row(filter, w * scale);
            }
        } else {
            uint16_t *o = (uint16_t *)row_buf;
            for (uint32_t x = 0; x < w; x++) {
                uint16_t v = (uint16_t)(active->bpp == 2u ? s16[x] : pack565(s32[x]));
                for (uint32_t k = 0; k < scale; k++) {
                    *o++ = v;
                }
            }
        }
        for (uint32_t k = 0; k < scale; k++) {
            uint32_t at = off_y + y * scale + k;
            if (at >= y0 && at < y1) {
                memcpy((uint8_t *)fb + (at * dev_w + off_x) * dev_bpp,
                       filter != SETTINGS_FILTER_SHARP && k == scale - 1u ? shade_buf : row_buf, bytes);
            }
        }
    }
}

static void blit_scaled(void *fb)
{
    blit_rows(fb, off_y, off_y + (uint32_t)active->height * scale);
}

/* 内存里的界面画布整屏写进后缓冲（只写帧缓冲）。 */
static void ui_copy_to_back(void)
{
    memcpy(back, ui_copy, dev_w * dev_h * dev_bpp);
}

/* 叠加层开始：内存里的界面画布换成游戏最后一帧放大后的画面；黑边可能留着上一次叠加层的内容，先清掉。 */
static void ui_copy_from_game(void)
{
    memset(ui_copy, 0, dev_w * dev_h * dev_bpp);
    blit_scaled(ui_copy);
}

/* 帧缓冲 fb 里放大的画面以外的部分（黑边）清零：只写不读。 */
static void clear_borders(void *fb)
{
    uint32_t h = (uint32_t)active->height * scale, w = (uint32_t)active->width * scale, row = dev_w * dev_bpp;
    uint8_t *p = (uint8_t *)fb;
    memset(p, 0, off_y * row);
    memset(p + (off_y + h) * row, 0, (dev_h - off_y - h) * row);
    for (uint32_t y = off_y; y < off_y + h; y++) {
        memset(p + y * row, 0, off_x * dev_bpp);
        memset(p + y * row + (off_x + w) * dev_bpp, 0, (dev_w - off_x - w) * dev_bpp);
    }
}

/* 放大的逆运算：每 scale 个像素取一个，换回画布的格式（屏幕的格式不比画布的粗，换回来不丢信息）。 */
static void unscale(const void *fb)
{
    uint32_t w = (uint32_t)active->width, h = (uint32_t)active->height;
    for (uint32_t y = 0; y < h; y++) {
        uint32_t row = (off_y + y * scale) * dev_w + off_x;
        for (uint32_t x = 0; x < w; x++) {
            uint32_t v = dev_bpp == 4u ? ((const uint32_t *)fb)[row + x * scale] : ((const uint16_t *)fb)[row + x * scale];
            if (active->bpp != dev_bpp) {
                v = active->bpp == 4u ? expand565(v) : pack565(v);
            }
            if (active->bpp == 4u) {
                ((uint32_t *)active->pixels)[y * w + x] = v;
            } else {
                ((uint16_t *)active->pixels)[y * w + x] = (uint16_t)v;
            }
        }
    }
}
#else
#define scale 0u
#define ui_in_ram 0
static void ui_copy_to_back(void) {}
static void ui_copy_from_game(void) {}
static void blit_scaled(void *fb) { (void)fb; }
static void unscale(const void *fb) { (void)fb; }
static void clear_borders(void *fb) { (void)fb; }
#endif

gwr_canvas *screen_init(void)
{
    if (!lit) {
        const hal_device *dev = hal_device_info();
        gwr_select_costs(dev->draw_costs); /* 之后建的画布都按这台设备的权重记绘制量 */
        dev_w = dev->screen_width;
        dev_h = dev->screen_height;
        dev_bpp = dev->display_bpp;
        front = hal_display_buffer(0);
        back = hal_display_buffer(1);
        spare = hal_display_buffer(2);
        memset(front, 0, dev_w * dev_h * dev_bpp);
        memset(back, 0, dev_w * dev_h * dev_bpp);
        if (spare != 0) {
            memset(spare, 0, dev_w * dev_h * dev_bpp);
        }
        void *pixels = back;
        active = &canvas;
#if HAL_SCALED_SCREEN
        if (dev_w != SCREEN_W || dev_h != SCREEN_H || dev_bpp != 2u) {
            pixels = logical;
            if (screen_density() == 2) {
                ui_in_ram = dev_w * dev_h <= UI_COPY_MAX;
                gwr_init(&ui_canvas, ui_in_ram ? (void *)ui_copy : back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
            }
        }
#endif
        hal_display_on(front);
        settings_apply_brightness();
        gwr_init(&canvas, pixels, SCREEN_W, SCREEN_H, 2);
#if HAL_SCALED_SCREEN
        if (pixels == logical) {
            layout();
        }
#endif
        lit = 1;
    }
    return &canvas;
}

gwr_canvas *screen_game(uint32_t tier, uint32_t ratios)
{
    screen_init();
#if HAL_SCALED_SCREEN
    native_w = 0;
    nat_num = nat_den = 1;
#else
    (void)ratios;
#endif
    if (tier == GW_TIER_CLASSIC) {
        active = &canvas;
#if HAL_SCALED_SCREEN
        if (canvas.pixels == logical) {
            layout();
        }
#endif
        return &canvas;
    }
#if HAL_SCALED_SCREEN
    uint32_t w = hal_device_info()->modern_width;
    if (tier == GW_TIER_MODERN && w >= SCREEN_MODERN_MIN_W && w <= SCREEN_MODERN_MAX_W) {
        gwr_init(&modern, logical, (int32_t)w, SCREEN_H, 4);
        memset(logical, 0, w * SCREEN_H * 4u);
        memset(stage, 0xFF, sizeof(stage)); /* 全是 GWR_STAGE_EMPTY */
        active = &modern;
        layout();
        modern_w = w;
        if (dev_bpp != 4u || !fit(w, SCREEN_H, &hd_num, &hd_den) || hd_num == hd_den) {
            hd_num = hd_den = 1;
        }
        /* 原生：在游戏做了的档里取放大后占屏幕最多的一档，画布放不进屏幕的档不用。 */
        static const uint32_t bits[3] = {GWP_SCREENS_4_3, GWP_SCREENS_3_2, GWP_SCREENS_16_9};
        static const uint32_t widths[3] = {GW_NATIVE_WIDTH_4_3, GW_NATIVE_WIDTH_3_2, GW_NATIVE_WIDTH_16_9};
        uint64_t best = 0;
        for (uint32_t k = 0; dev_bpp == 4u && k < 3u; k++) {
            uint32_t n, d;
            if ((ratios & bits[k]) != 0 && fit(widths[k], GW_NATIVE_HEIGHT, &n, &d)) {
                uint64_t area = (uint64_t)px(widths[k], n, d) * px(GW_NATIVE_HEIGHT, n, d);
                if (area > best) {
                    best = area;
                    native_w = widths[k];
                    nat_num = n;
                    nat_den = d;
                }
            }
        }
        screen_mode = GW_SCREEN_PIXEL;
        return &modern;
    }
#endif
    return 0;
}

gwr_canvas *screen_canvas(void)
{
    return active;
}

uint32_t screen_game_density(void)
{
#if HAL_SCALED_SCREEN
    uint32_t n, d;
    screen_game_scale(&n, &d);
    return (n + d - 1u) / d;
#else
    return 1;
#endif
}

void screen_game_scale(uint32_t *num, uint32_t *den)
{
#if HAL_SCALED_SCREEN
    *num = active != &modern ? 1u : native_w != 0 ? nat_num : hd_num;
    *den = active != &modern ? 1u : native_w != 0 ? nat_den : hd_den;
#else
    *num = *den = 1;
#endif
}

uint32_t screen_best_mode(void)
{
#if HAL_SCALED_SCREEN
    if (active != &modern || dev_bpp != 4u) {
        return GW_SCREEN_PIXEL;
    }
    if (native_w != 0) {
        return GW_SCREEN_NATIVE;
    }
    return hd_num > hd_den ? GW_SCREEN_HD : GW_SCREEN_PIXEL;
#else
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t screen_set_mode(uint32_t mode)
{
#if HAL_SCALED_SCREEN
    if (active != &modern) {
        return GW_SCREEN_PIXEL;
    }
    if (mode == GW_SCREEN_HD && native_w != 0) {
        mode = GW_SCREEN_NATIVE; /* 能用原生的游戏高于像素的一层只有原生 */
    }
    if (mode > screen_best_mode()) {
        mode = screen_best_mode();
    }
    if (mode == screen_mode) {
        return mode;
    }
    uint32_t w = modern_w, h = SCREEN_H, n = 1, d = 1, lw = modern_w, lh = SCREEN_H;
    uint32_t *pixels = logical;
    if (mode == GW_SCREEN_HD) {
        n = hd_num;
        d = hd_den;
        w = hd_px(modern_w);
        h = hd_px(SCREEN_H);
        pixels = hd_pixels;
    } else if (mode == GW_SCREEN_NATIVE) {
        n = nat_num;
        d = nat_den;
        lw = native_w;
        lh = GW_NATIVE_HEIGHT;
        w = px(lw, n, d);
        h = px(lh, n, d);
        pixels = hd_pixels;
    }
    if (pixels != modern.pixels) {
        resample((const uint32_t *)modern.pixels, (uint32_t)modern.width, (uint32_t)modern.height, pixels, w, h);
    } else {
        memset(pixels, 0, w * h * 4u);
    }
    modern.pixels = pixels;
    modern.width = (int32_t)w;
    modern.height = (int32_t)h;
    memset(stage, 0xFF, sizeof(stage)); /* 逻辑大小变了，暂存区重新全是 GWR_STAGE_EMPTY */
    gwr_set_scale(&modern, n, d, (int32_t)lw, (int32_t)lh, stage);
    screen_mode = mode;
    memset(front, 0, dev_w * dev_h * dev_bpp); /* 画面的位置和大小变了，黑边重新清 */
    memset(back, 0, dev_w * dev_h * dev_bpp);
    if (spare != 0) {
        memset(spare, 0, dev_w * dev_h * dev_bpp);
    }
    layout();
    return mode;
#else
    (void)mode;
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t screen_mode_now(void)
{
#if HAL_SCALED_SCREEN
    return active == &modern ? screen_mode : GW_SCREEN_PIXEL;
#else
    return GW_SCREEN_PIXEL;
#endif
}

uint32_t *screen_stage(void)
{
#if HAL_SCALED_SCREEN
    return stage;
#else
    return 0;
#endif
}

uint32_t screen_density(void)
{
#if HAL_SCALED_SCREEN
    const hal_device *dev = hal_device_info();
    return dev->screen_width >= 2u * SCREEN_W && dev->screen_height >= 2u * SCREEN_H ? 2u : 1u;
#else
    return 1;
#endif
}

int screen_filters(void)
{
#if HAL_SCALED_SCREEN
    return screen_density() == 2 && hal_device_info()->display_bpp == 4u;
#else
    return 0;
#endif
}

gwr_canvas *screen_ui(void)
{
    return screen_density() == 2 ? &ui_canvas : active;
}

/* 刚显示的后缓冲成了前缓冲；新的后缓冲是离开屏幕最久的那块（有第三块时是它，旧的前缓冲排到最后）。 */
static void swap(void)
{
    void *shown = back;
    if (spare != 0) {
        back = spare;
        spare = front;
    } else {
        back = front;
    }
    front = shown;
}

/* ---- 叠在最上面的提示（音量提示，apps/ui.c）：显示之前画在后缓冲上，不碰界面和游戏的画布 ---- */
static void (*osd_draw)(gwr_canvas *c);
static gwr_canvas osd_canvas;
enum { SHOWN_NONE, SHOWN_UI, SHOWN_GAME, SHOWN_OVERLAY };
static int last_shown; /* 最近一次显示的是什么：重新显示（screen_redisplay）时照原样再来一次 */

void screen_set_osd(void (*draw)(gwr_canvas *c))
{
    osd_draw = draw;
}

/* ---- 盖在游戏画面上的一层（纪录的结算条和成就牌子，apps/records_ui.c） ----
 * 显示游戏的一帧之前画，只画在游戏的画面里（放大时不碰黑边：黑边只在初始化时清过）。画之前先报要盖住的行
 * （screen_layer_rows）：
 * - 游戏的画面放大显示时，把这几行的画面拼进内存里的界面画布，在那上面画，画完整行写进后缓冲。原因：磨砂玻璃和文字要读
 *   底下的画面，帧缓冲不经缓存，逐像素读很慢（RG34XX 上直接画在后缓冲上，结算条每帧要 8 毫秒以上）。游戏运行时这块画布没人用，
 *   打开系统菜单时整块重写；
 * - 游戏直接画在后缓冲上时（没有放大），存下这几行，显示后还原，游戏的画布上没有它。 */
static void (*layer_draw)(gwr_canvas *c);
static gwr_canvas layer_canvas;
#if HAL_SCALED_SCREEN
#define LAYER_SAVE_MAX (1920u * 4u * 200u)
#else
#define LAYER_SAVE_MAX (320u * 2u * 48u) /* G&W：结算条和成就牌子各 22 行（AHB SRAM 紧） */
#endif
HAL_BULK_BSS static uint8_t layer_save[LAYER_SAVE_MAX];
static int32_t layer_rows[4][2];
static uint32_t layer_bands, layer_used;

void screen_set_layer(void (*draw)(gwr_canvas *c))
{
    layer_draw = draw;
}

#if HAL_SCALED_SCREEN
static int scaled_rows(int32_t y0, int32_t y1)
{
    int32_t top = (int32_t)off_y, end = (int32_t)(off_y + (uint32_t)active->height * scale);
    y0 = y0 < top ? top : y0;
    y1 = y1 > end ? end : y1;
    if (y1 <= y0 || !ui_in_ram) {
        return 0; /* 界面画布不在内存里的屏幕：直接画在后缓冲上，游戏的画面每帧整块贴上，不用存 */
    }
    if (layer_bands == 4u) {
        return -1;
    }
    blit_rows(ui_copy, (uint32_t)y0, (uint32_t)y1);
    layer_rows[layer_bands][0] = y0;
    layer_rows[layer_bands][1] = y1;
    layer_bands++;
    return 0;
}

/* 画好的行写进后缓冲（只写帧缓冲，不碰黑边）。 */
static void scaled_rows_to_back(void)
{
    size_t row = (size_t)dev_w * dev_bpp, x = (size_t)off_x * dev_bpp, n = (size_t)active->width * scale * dev_bpp;
    for (uint32_t i = 0; i < layer_bands; i++) {
        for (int32_t y = layer_rows[i][0]; y < layer_rows[i][1]; y++) {
            memcpy((uint8_t *)back + (size_t)y * row + x, (const uint8_t *)ui_copy + (size_t)y * row + x, n);
        }
    }
    layer_bands = 0;
}
#endif

int screen_layer_rows(int32_t y0, int32_t y1)
{
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        return scaled_rows(y0, y1);
    }
#endif
    y0 = y0 < 0 ? 0 : y0;
    y1 = y1 > (int32_t)dev_h ? (int32_t)dev_h : y1;
    if (y1 <= y0) {
        return 0;
    }
    size_t row = (size_t)dev_w * dev_bpp, n = (size_t)(y1 - y0) * row;
    if (layer_bands == 4u || layer_used + n > sizeof(layer_save)) {
        return -1;
    }
    memcpy(layer_save + layer_used, (uint8_t *)back + (size_t)y0 * row, n);
    layer_rows[layer_bands][0] = y0;
    layer_rows[layer_bands][1] = y1;
    layer_bands++;
    layer_used += n;
    return 0;
}

static void draw_layer(void)
{
    layer_bands = layer_used = 0;
    if (layer_draw == 0) {
        return;
    }
    gwr_init(&layer_canvas, back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        layer_canvas.pixels = ui_in_ram ? (void *)ui_copy : back;
        gwr_set_clip(&layer_canvas, (gw_rect){(int16_t)off_x, (int16_t)off_y, (int16_t)((uint32_t)active->width * scale),
                                              (int16_t)((uint32_t)active->height * scale)});
    }
#endif
    layer_draw(&layer_canvas);
#if HAL_SCALED_SCREEN
    if (scale != 0) {
        scaled_rows_to_back();
    }
#endif
}

/* 显示之后：后缓冲换成了刚显示的那一帧的副本，把盖住的行还原成游戏画的样子。 */
static void restore_layer(void)
{
    size_t row = (size_t)dev_w * dev_bpp, at = 0;
    for (uint32_t i = 0; i < layer_bands; i++) {
        size_t n = (size_t)(layer_rows[i][1] - layer_rows[i][0]) * row;
        memcpy((uint8_t *)back + (size_t)layer_rows[i][0] * row, layer_save + at, n);
        at += n;
    }
    layer_bands = layer_used = 0;
}

/* 只在后缓冲每次都整块重写的时候画（密度 2，界面在内存里或游戏放大后贴上去）：提示不会留在画面里。 */
static void draw_osd(int rewritten)
{
    if (osd_draw != 0 && rewritten && screen_density() == 2) {
        gwr_init(&osd_canvas, back, (int32_t)dev_w, (int32_t)dev_h, dev_bpp);
        osd_draw(&osd_canvas);
    }
}

void screen_redisplay(void)
{
    if (last_shown == SHOWN_GAME && scale != 0) {
        blit_scaled(back);
        draw_layer();
        draw_osd(1);
        hal_display_show(back);
        swap();
    } else if ((last_shown == SHOWN_UI || last_shown == SHOWN_OVERLAY) && ui_in_ram) {
        ui_copy_to_back();
        draw_osd(1);
        hal_display_show(back);
        if (last_shown == SHOWN_UI) {
            swap(); /* 叠加层不交换：前缓冲一直是游戏的最后一帧 */
        }
    }
}

void screen_present_ui(void)
{
    if (screen_density() != 2) {
        screen_present();
        return;
    }
    last_shown = SHOWN_UI;
    if (ui_in_ram) {
        ui_copy_to_back();
        draw_osd(1);
        hal_display_show(back);
        swap();
        return;
    }
    hal_display_show(back);
    swap();
    memcpy(back, front, dev_w * dev_h * dev_bpp);
    ui_canvas.pixels = back;
}

void screen_overlay_begin(void)
{
    if (screen_density() != 2) {
        return;
    }
    if (ui_in_ram) { /* 叠加层画在内存里游戏最后一帧放大后的画面上 */
        ui_copy_from_game();
        return;
    }
    blit_scaled(back); /* 后缓冲现在是游戏的最后一帧，叠加层按原生分辨率画在它上面 */
    ui_canvas.pixels = back;
}

void screen_present(void)
{
    last_shown = SHOWN_GAME;
    if (scale != 0) {
        blit_scaled(back); /* 黑边在初始化时清过，之后没有人画（提示画在画面中间，不碰黑边） */
    }
    draw_layer();
    draw_osd(scale != 0);
    hal_display_show(back);
    swap();
    if (scale == 0) {
        memcpy(back, front, dev_w * dev_h * dev_bpp);
        restore_layer();
        active->pixels = back;
    }
}

const void *screen_shown(void)
{
    return front;
}

void screen_wait_frame(void)
{
    hal_display_show(front);
}

void screen_show_overlay(void)
{
    if (scale != 0 && screen_density() != 2) {
        blit_scaled(back);
    }
    last_shown = SHOWN_OVERLAY;
    if (ui_in_ram) {
        ui_copy_to_back();
    }
    draw_osd(ui_in_ram);
    hal_display_show(back);
}

void screen_close_overlay(void)
{
    if (ui_in_ram) {
        /* 叠加层整屏写过后缓冲：游戏画面的部分下一帧会重画，只要把黑边清掉；前缓冲还是游戏的最后一帧 */
        clear_borders(back);
    } else if (screen_density() == 2) {
        memcpy(back, front, dev_w * dev_h * dev_bpp); /* 界面画在后缓冲上，画布（游戏的最后一帧）没动过 */
    } else if (scale != 0) {
        unscale(front);
    } else {
        memcpy(back, front, dev_w * dev_h * dev_bpp);
    }
    hal_display_show(front);
}

void screen_message(const char *title, const char *text)
{
    /* 提示画在经典档的画布上（逻辑分辨率，大屏上放大）：它只在出错时出现，不值得为它再准备一套原生分辨率的画法。 */
    gwr_canvas *c = screen_game(GW_TIER_CLASSIC, 0);
    gwr_set_clip(c, (gw_rect){0, 0, SCREEN_W, SCREEN_H});
    gwr_clear(c, 0x000084u); /* 深蓝 */
    gwr_draw_text(c, 16, 96, title, 0xFFFFFFu);
    /* 按空格换行，每行最多 48 个字符。 */
    char line[49];
    int32_t y = 116;
    const char *p = text;
    while (*p != '\0' && y < SCREEN_H - 8) {
        uint32_t n = 0, cut = 0;
        while (p[n] != '\0' && n < sizeof(line) - 1) {
            if (p[n] == ' ') {
                cut = n;
            }
            n++;
        }
        if (p[n] != '\0' && cut > 0) {
            n = cut;
        }
        memcpy(line, p, n);
        line[n] = '\0';
        gwr_draw_text(c, 16, y, line, 0xFFFF00u);
        p += n;
        while (*p == ' ') {
            p++;
        }
        y += 12;
    }
    if (screen_density() == 2) {
        memset(back, 0, dev_w * dev_h * dev_bpp); /* 四周可能留着界面的内容 */
    }
    screen_present();
}
