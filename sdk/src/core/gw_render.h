/* 软件渲染器：把 gw_api 的 gfx 操作画进帧缓冲。Host Runtime 和固件共用这份代码，所以两端的截图逐像素相同。
 * 不分配内存，不依赖 libc 以外的东西。
 *
 * 像素格式随档位（gw_common.h 的 GW_TIER_*）：经典档是 RGB565（每像素 2 字节），现代档是 0x00RRGGBB（4 字节）。
 * “原生值”指画布像素格式下的值。经典档的颜色一进来就截成 RGB565，所以经典档的画面与只有 RGB565 时逐像素相同。
 * G&W 的固件用 -DGWR_RGB565_ONLY 编译，只有经典档的代码。 */
#ifndef GW_RENDER_H
#define GW_RENDER_H

#include "gw/gw_api.h"

/* gwr_image.colors 的一种取值：真彩色图的每个像素是 4 字节的 0xAARRGGBB（直通 alpha，高清图像），只按物理像素取样画。 */
#define GWR_RGBA 5u

/* 解析后的图像，像素直接指向资源数据。
 *   - 索引图（资源）：first_char 不为 0，pixels 是索引，colors 是自带调色板的颜色数（0 表示用画布的调色板），
 *     自带的调色板紧挨在 pixels 前面，元素是画布的原生值（见 gwa.h：经典档的游戏包存 RGB565，现代档存 32 位）。
 *   - 真彩色图（画布、游戏算出的像素块）：first_char 为 0，colors 是每像素的字节数：2 是 RGB565（经典档的画布），
 *     4 是 0x00RRGGBB（现代档的画布，或者游戏给的 gw_color）。
 * 原因：结构体要放得进图像缓存预留的 16 字节，没有地方再加字段。 */
typedef struct gwr_image {
    uint16_t width;
    uint16_t height;
    uint16_t frames;
    uint8_t first_char;   /* 当作字体时第 0 帧的字符，已把 0 换成 32；0 表示真彩色图 */
    uint8_t colors;
    const uint8_t *pixels;
} gwr_image;

/* 画布：像素按物理像素存放；倍数 snum / sden 是一个逻辑像素占多少物理像素（gw_api.h 的“画面模式”），可以是小数
 * （1080 行的屏是 9/2）。逻辑坐标 v 落在物理像素 gwr_px(c, v) = round(v × 倍数) 的边上，相邻的逻辑像素共用边界。
 * 坐标、绘制原点是逻辑的，裁剪区存两份：物理的（gwr_px 换算）和逻辑的。
 * 倍数大于 1 时（只有 4 字节的画布），原来的绘制先按逻辑像素画进暂存区 stage（逻辑大小，没画过的是 GWR_STAGE_EMPTY），
 * 画完把画过的范围逐块放大（小数倍数时块一宽一窄）、按混合方式写进物理像素，再把暂存区恢复成空的。原因：原来那一大套
 * 绘制代码不用改；高清的画法（fill_shape、按物理像素取样的图像）直接画物理像素。 */
typedef struct gwr_canvas {
    void *pixels;         /* width × height 个原生值，按行存放 */
    int32_t width;        /* 物理像素 */
    int32_t height;
    uint8_t bpp;          /* 每像素字节数：2（经典档，RGB565）或 4（现代档，0x00RRGGBB） */
    uint8_t scale;        /* 倍数向上取整（1–6）：判断是不是高清的目标、挑字形和素材的密度用 */
    uint16_t snum, sden;  /* 精确的倍数 snum / sden（整数倍时 sden 是 1） */
    int32_t lw, lh;       /* 逻辑大小（倍数是 1 时就是 width、height） */
    int32_t lclip_x0, lclip_y0, lclip_x1, lclip_y1; /* 逻辑的裁剪区（原来的绘制画进暂存区时用） */
    int32_t clip_x0, clip_y0, clip_x1, clip_y1; /* 半开区间 [x0, x1) × [y0, y1)，物理像素 */
    int32_t origin_x, origin_y;                 /* 绘制原点（逻辑像素）：除 clear 和裁剪区外，所有坐标都加上它 */
    uint8_t blend;                              /* GW_BLEND_* */
    uint16_t blend_weight;                      /* 混合的权重：经典档 0..32，现代档 0..256，由不透明度换算（见 gw_api.h） */
    uint32_t cost;                              /* 绘制量：画过的操作累计的单位数（规则见下），到 UINT32_MAX 封顶 */
    const struct gwr_costs *costs;              /* 记绘制量的权重（gwr_init 时选定的那套） */
    uint32_t *stage;                            /* 倍数大于 1 时的暂存区：lw × lh 个 */
    int32_t dirty_x0, dirty_y0, dirty_x1, dirty_y1; /* 一次绘制在画布上画过的范围（暂存区用，逻辑像素） */
    union {                                     /* 调色板的原生值：经典档用 p16，现代档用 p32 */
        uint16_t p16[256];
        uint32_t p32[256];
    } palette;
} gwr_canvas;

/* 逻辑坐标 v（可以是负数）落在第几个物理像素的边上：round(v × snum / sden)，整数倍时就是 v × snum。 */
static inline int64_t gwr_px(const gwr_canvas *c, int64_t v)
{
    if (c->sden <= 1u) {
        return v * c->snum;
    }
    int64_t n = v * c->snum * 2 + c->sden, d = 2 * (int64_t)c->sden;
    return n >= 0 ? n / d : -((-n + d - 1) / d);
}

/* 暂存区里没画过的像素：原生值只有低 24 位，不会和它相同。 */
#define GWR_STAGE_EMPTY 0xFFFFFFFFu

/* 绘制量：估算 CPU 软件渲染的开销，用来检查每帧的绘制预算。按操作覆盖的区域、行数等算，不逐像素计时。
 * 各种画法的快慢比例在不同的 CPU 上差得多（G&W 的 Cortex-M7 上 64 位运算和每次调用的开销贵得多），所以每台设备
 * 一套权重（gwr_costs，按设备实测定），绘制量和预算都是那台设备的数；同一串绘制命令在同一台设备上算出的数处处相同
 * （桌面的 gw test 按设备描述文件的 draw_costs 选同一套）。下面是每项怎么算，括号里是用到的权重：
 *   - 每个绘制调用（call）；横线段（矩形、圆、三角形的实心填充）每段一行（span），每个像素 fill[混合方式]；
 *     其余画法的像素按下面写的乘混合方式的权重（px[混合方式]）；
 *   - clear 每 clear_div 个像素算 1；一像素的线每个像素 px + line_px；圆每行再加 circle_row，三角形每行再加 tri_row；
 *   - 图像按整块算（透明的像素也算）：每像素 blit_k × px + blit_a，每行 blit_row；旋转缩放按外接矩形，
 *     每像素 xform_k × px + xform_a，真正画了的像素再加 xform_drawn；
 *   - 内置字体每个点 dot_k × px + dot_a；图像字体每个字形整块 font_k × px + font_a；渐变填充每像素
 *     grad_k × px + grad_a；瓦片层非空瓦片的像素 tile_k × px + tile_a、每段（一行里的一块瓦片）tile_run，
 *     空格子的每段 tile_empty，落在地图里的每一行 tile_row；
 *   - 倍数大于 1 的目标上，原来的绘制按物理像素算：上面按逻辑像素算出的数（不含 call）乘倍数的平方，暂存时不混合；
 *   - 高清的画法按外接矩形里的物理像素算：fill_shape 每像素 shape_px，渐变、柔边、边框各加 shape_grad、
 *     shape_feather、shape_stroke（shape_sum 为 0 时三项只取最大的一项），混合时再加 (px − 1) × shape_blend，
 *     外接矩形的宽加高每像素 shape_edge（线段 shape_line_edge）；按物理像素取样的图像最近点每像素 hd_k × px + hd_a，
 *     旋转缩放再加 hd_xform，双线性不混合 hd_smooth[0]、混合 hd_smooth[1]；画布模糊每像素 blur；
 *     平滑字每个字形整块 tfont_k × px + tfont_a，描边再乘 (2r + 1) × tfont_outline。 */
typedef struct gwr_costs {
    uint32_t call, span, clear_div, fill[4], px[4]; /* fill、px 的下标是 GW_BLEND_* */
    uint32_t line_px, circle_row, tri_row;
    uint32_t blit_k, blit_a, blit_row, xform_k, xform_a, xform_drawn;
    uint32_t dot_k, dot_a, font_k, font_a, grad_k, grad_a, tile_k, tile_a, tile_run, tile_empty, tile_row;
    uint32_t shape_px, shape_grad, shape_feather, shape_stroke, shape_sum, shape_blend, shape_edge, shape_line_edge;
    uint32_t hd_k, hd_a, hd_xform, hd_smooth[2], blur, tfont_k, tfont_a, tfont_outline;
} gwr_costs;

/* 各套权重（设备描述文件 profile.json 的 draw_costs）：
 * GWR_COSTS_STD 按 RG34XX 上的实测定（docs/target-rg34xx.md 的“性能约束”）：真实画面折合每单位约 9ns，预算的 1200000
 * 单位约 11ms；没写 draw_costs 的设备都用它。GWR_COSTS_GNW 按 G&W 上逐项的实测定（docs/target-hardware.md 的
 * “绘制预算”）：1 单位约是整屏不透明填充的 1 个像素（约 2.3 个周期）。 */
#define GWR_COSTS_STD 0u
#define GWR_COSTS_GNW 1u
extern const gwr_costs gwr_costs_table[2];
/* 之后 gwr_init 的画布用哪一套（不认识的编号用 GWR_COSTS_STD）；平台启动时按设备参数调一次。 */
void gwr_select_costs(uint32_t id);

/* 默认调色板：0 透明，1–15 是有名字的颜色（与 gw.h 的 GW_BLACK 等一致），
 * 16–231 是 6×6×6 的颜色立方体，232–255 是 24 级灰。 */
void gwr_default_palette(gw_color out[256]);

/* 初始化画布：bpp 是每像素字节数（2 或 4），默认调色板，裁剪区为整屏，原点 (0, 0)，不混合，绘制量为 0。 */
void gwr_init(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp);

/* 颜色在这块画布上的原生值；反过来，原生值展开成 0xRRGGBB（RGB565 的高位复制到低位）。 */
uint32_t gwr_native(const gwr_canvas *c, gw_color color);
gw_color gwr_color(const gwr_canvas *c, uint32_t native);

/* 校验资源数据并填好 img。数据不合法时返回 -1。 */
int gwr_image_parse(gwr_image *img, const void *data, uint32_t len);

void gwr_clear(gwr_canvas *c, gw_color color);
void gwr_fill_rect(gwr_canvas *c, gw_rect rect, gw_color color);
void gwr_set_clip(gwr_canvas *c, gw_rect rect);
void gwr_set_palette(gwr_canvas *c, const gw_color *colors, uint32_t first, uint32_t count);
void gwr_draw_image(gwr_canvas *c, const gwr_image *img, uint32_t frame, int32_t x, int32_t y, uint32_t flags);
/* 解析后的点阵字体（gwa.h 的 gwa_font）：数据直接指向资源。结构体要放得进字体缓存预留的 16 字节。 */
typedef struct gwr_font {
    const uint8_t *data; /* gwa_font 文件头 */
    uint16_t height;
    uint16_t glyphs;
    uint16_t missing;
} gwr_font;

/* 校验字体资源并填好 font（码位从小到大、位图都在数据里）。数据不合法时返回 -1。 */
int gwr_font_parse(gwr_font *font, const void *data, uint32_t len);
/* 用点阵字体写 UTF-8 文字 / 用大号系统字体写 ASCII 文字（规则见 gw_api.h 的 draw_text）。 */
void gwr_draw_text_font(gwr_canvas *c, const gwr_font *font, int32_t x, int32_t y, const char *text, gw_color color);
void gwr_draw_text_large(gwr_canvas *c, int32_t x, int32_t y, const char *text, gw_color color);
/* 用点阵字体写的文字最长一行的宽度。 */
int32_t gwr_text_width_font(const gwr_font *font, const char *text);
/* 一个字形的位图：font->height 行，每行 (width + 7) / 8 个字节，最高位在左；advance 是往右走的像素数。
 * 字体里没有这个字符时返回 NULL，width 为 0，advance 是 font->missing。系统界面按自己的倍数画字时用。 */
const uint8_t *gwr_font_glyph(const gwr_font *font, uint32_t code, int32_t *width, int32_t *advance);
/* 从 *s 解出一个 UTF-8 字符，*s 往后移；不合法的字节解成 0xFFFD，只吃掉一个字节。 */
uint32_t gwr_utf8_next(const char **s);

/* 平滑字（gwa.h 的 gwa_tfont）：文件头和字符表先读进来（data）；1 倍的字形表用到时再读（block）；有轮廓的，高清模式下
 * 按目标的倍数现画一份（hd，gwr_tfont_raster）。数据直接指向资源或者调用方给的内存。 */
typedef struct gwr_tfont {
    const uint8_t *data;  /* 文件头和字符表 */
    const uint8_t *block; /* 1 倍的字形表和位图；没读进来时为 NULL */
    uint32_t block_len;
    const uint8_t *hd;    /* 按 hd_n / hd_d 倍现画的字形表和位图，格式和 block 一样；没有时为 NULL */
    uint32_t hd_len;
    uint16_t hd_n, hd_d;
    uint16_t glyphs;
    uint16_t line;
    int32_t missing;
} gwr_tfont;

/* 校验文件头和字符表（len 是读进来的字节数，至少到字符表的末尾）并填好 f，各块清空。数据不合法时返回 -1。 */
int gwr_tfont_parse(gwr_tfont *f, const void *data, uint32_t len);
/* 1 倍的字形表（outline 为 0）或者轮廓表（outline 为 1）在资源里的位置和长度（size 是整个资源的字节数）；没有时返回 -1。 */
int gwr_tfont_block_range(const gwr_tfont *f, int outline, uint32_t size, uint32_t *offset, uint32_t *len);
/* 校验读进来的 1 倍的字形表并接到 f 上。数据不合法时返回 -1。 */
int gwr_tfont_set_block(gwr_tfont *f, const void *block, uint32_t len);
#ifndef GWR_RGB565_ONLY
/* 按 n / d 倍现画全部字形要的内存：*out 是画好的字形表加位图的字节数（上限），*scratch 是画一个字形时临时要的字节数。
 * outline 是读进来的轮廓表（len 字节）。轮廓不合法或者太大时返回 -1。 */
int gwr_tfont_raster_size(const gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, uint32_t *out,
                          uint32_t *scratch);
/* 按 n / d 倍现画全部字形，写进 out（gwr_tfont_raster_size 给的字节数，4 字节对齐），接到 f 的 hd 上。算法和
 * tools/assets/aafont.go 相同：整数倍时和 gw pack 画的逐字节相同。 */
int gwr_tfont_raster(gwr_tfont *f, const void *outline, uint32_t len, uint32_t n, uint32_t d, void *out, uint32_t out_len,
                     void *scratch, uint32_t scratch_len);
#endif
/* 用平滑字写 UTF-8 文字 / 量最长一行的宽度（16.16 的逻辑像素）。规则见 gw_api.h 的 draw_text_ex、text_width_ex。
 * 倍数是 1 的目标用 1 倍的字形；倍数大于 1 时用倍数正好的 hd，没有就把 1 倍的放大（整数倍）或者 1:1 画（小数倍）。
 * 要用的那一块没读进来时只画没有的字符的空心框。
 * 绘制量：每个字形按它在裁剪区里的物理像素算（权重见上面的“绘制量”），描边再乘 2r + 1（r 是描边的物理像素）；
 * 阴影和描边各算一遍。 */
void gwr_draw_text_tfont(gwr_canvas *c, const gwr_tfont *f, const char *text, const gw_text_draw *d);
gw_fixed gwr_text_width_tfont(const gwr_tfont *f, const char *text);

/* 把一块真彩色像素包成一帧的图像：bpp 为 2 时是 RGB565（经典档的画布），为 4 时是 0x00RRGGBB。 */
void gwr_image_pixels(gwr_image *img, const void *pixels, uint32_t width, uint32_t height, uint32_t bpp);
/* 以下各项的规则见 gw_api.h 里同名的 gfx 函数。 */
void gwr_fill_gradient(gwr_canvas *c, gw_rect rect, gw_color from, gw_color to, uint32_t flags);
/* tiles 是解析后的瓦片图（layer->tiles 不用）。 */
void gwr_draw_tile_layer(gwr_canvas *c, const gwr_image *tiles, const gw_tile_layer *layer);
void gwr_set_origin(gwr_canvas *c, int32_t x, int32_t y);
void gwr_set_blend(gwr_canvas *c, uint32_t mode, uint32_t alpha);
void gwr_draw_line(gwr_canvas *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color);
void gwr_draw_rect(gwr_canvas *c, gw_rect rect, gw_color color);
void gwr_draw_circle(gwr_canvas *c, int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill);
void gwr_fill_triangle(gwr_canvas *c, int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color color);
void gwr_draw_image_ex(gwr_canvas *c, const gwr_image *img, uint32_t frame, const gw_image_draw *draw);
void gwr_draw_tiles(gwr_canvas *c, const gwr_image *tiles, const uint8_t *map, uint32_t map_w,
                    uint32_t map_h, int32_t x, int32_t y);
void gwr_draw_text(gwr_canvas *c, int32_t x, int32_t y, const char *text, gw_color color);
/* 用图像当等宽字体写字（规则见 gw_api.h 的 draw_text）。 */
void gwr_draw_text_image(gwr_canvas *c, const gwr_image *font, int32_t x, int32_t y, const char *text, gw_color color);

/* ---- 高清（gw_api.h 的“画面模式”） ---- */

/* 设倍数 num / den（1 到 6）、逻辑大小 lw × lh 和暂存区（倍数大于 1 时要有：lw × lh 个，全是 GWR_STAGE_EMPTY），
 * 裁剪区复位成整个画布。width、height 要正好是 gwr_px(lw)、gwr_px(lh)；不合要求或者是 2 字节的画布时倍数是 1。 */
void gwr_set_scale(gwr_canvas *c, uint32_t num, uint32_t den, int32_t lw, int32_t lh, uint32_t *stage);
/* 把 sw × sh 的真彩色图（0xAARRGGBB，straight alpha）缩放成 dw × dh：每个新像素按它盖住的旧像素的面积加权，
 * 颜色按 alpha 加权（透明的像素不把颜色带进来），四舍五入；放大时一样按面积算。全部整数运算，sw、dw 不超过 2048。
 * 小数倍数的屏上，高清图像第一次用到时按本机的倍数缩好一份，之后 1:1 复制（docs/sdk-and-abi.md 的“性能”）。 */
void gwr_resample_rgba(const uint32_t *src, uint32_t sw, uint32_t sh, uint32_t *dst, uint32_t dw, uint32_t dh);
/* 画图像的一帧，图像（画布）自己的倍数是 inum / iden；gwr_draw_image_ex 就是 1 / 1。 */
void gwr_draw_image_scaled(gwr_canvas *c, const gwr_image *img, uint32_t inum, uint32_t iden, uint32_t frame,
                           const gw_image_draw *d);
void gwr_fill_shape(gwr_canvas *c, const gw_shape *s);
/* 把一块像素（width × height 个原生值，每个 bpp 字节，倍数 snum / sden）模糊（规则见 gw_api.h 的 canvas_blur），
 * 绘制量记在 c 上。 */
void gwr_blur(gwr_canvas *c, void *pixels, int32_t width, int32_t height, uint32_t bpp, uint32_t snum, uint32_t sden,
              gw_fixed radius);

#endif
