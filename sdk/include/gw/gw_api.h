/* 游戏与系统之间的 ABI（v2）：入口函数、事件和系统服务函数表。
 * 游戏只导出 gw_main；所有系统服务都通过入口传入的 const gw_api* 访问。
 * 资源用整数句柄表示，API 不向游戏暴露系统内部的指针，以后加特权隔离时只需把入口换成 SVC。
 * 版本规则见 gw_common.h。 */
#ifndef GW_API_H
#define GW_API_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

/* ---- 基本类型 ---- */

typedef uint32_t gw_handle;        /* 资源句柄，0 表示无效 */
/* 颜色：0xRRGGBB，红、绿、蓝各 8 位，最高的字节不用。经典档按 RGB565 画（每个分量取高位），现代档按 8 位画。 */
typedef uint32_t gw_color;
typedef int32_t  gw_fixed;         /* 16.16 定点数 */

typedef struct gw_rect {
    int16_t x, y, w, h;
} gw_rect;

/* ---- 生命周期事件 ---- */

typedef uint32_t gw_event;
#define GW_EVENT_INIT           1u  /* 初始化 */
#define GW_EVENT_UPDATE         2u  /* 固定步长的逻辑更新，频率等于游戏声明的帧率 */
#define GW_EVENT_RENDER         3u  /* 绘制 */
#define GW_EVENT_SUSPEND        4u  /* 休眠前（是否保留取决于休眠模型，待定） */
#define GW_EVENT_RESUME         5u  /* 唤醒后 */
#define GW_EVENT_LOW_BATTERY    6u  /* 电量低 */
#define GW_EVENT_EXIT_REQUESTED 7u  /* 即将退出，限时保存 */
#define GW_EVENT_SHUTDOWN       8u  /* 结束 */
#define GW_EVENT_MENU_CLOSED    9u  /* 系统菜单（GAME 键）关闭，接着运行下一帧；游戏可以借此先倒计时再恢复 */
#define GW_EVENT_SEAT_LEFT      10u /* ABI 2.13：对局里席位 arg 断线或退出，下一帧之前发；游戏把它交给 CPU 打完 */

/* ---- 逻辑按键（位掩码） ---- */

#define GW_BUTTON_UP     (1u << 0)
#define GW_BUTTON_DOWN   (1u << 1)
#define GW_BUTTON_LEFT   (1u << 2)
#define GW_BUTTON_RIGHT  (1u << 3)
#define GW_BUTTON_A      (1u << 4)
#define GW_BUTTON_B      (1u << 5)
#define GW_BUTTON_START  (1u << 6)
#define GW_BUTTON_SELECT (1u << 7)
/* 现代档才有的按键。现代掌机都有 X、Y、L1、R1，L2、R2 不一定有（用 buttons_available 判断）。 */
#define GW_BUTTON_X      (1u << 8)
#define GW_BUTTON_Y      (1u << 9)
#define GW_BUTTON_L1     (1u << 10)
#define GW_BUTTON_R1     (1u << 11)
#define GW_BUTTON_L2     (1u << 12)
#define GW_BUTTON_R2     (1u << 13)

/* ---- 子表 ----
 * 每个子表以 size 开头，等于系统实现的子表字节数。游戏调用某个字段前，
 * 先用 GW_HAS(table, field) 确认系统的子表足够长；字段只追加，不重排、不删除。 */

#define GW_HAS(table, field) \
    ((table)->size >= offsetof(__typeof__(*(table)), field) + sizeof((table)->field))

/* ---- 绘制用的常量和参数（各项的用法见 gw_gfx_api 里的说明） ---- */

#define GW_FLIP_X    (1u << 0)
#define GW_FLIP_Y    (1u << 1)
#define GW_DRAW_TINT (1u << 2) /* draw_image_ex：图像里不透明的像素都画成 tint（闪白、影子、剪影） */
#define GW_DRAW_KEYED (1u << 3) /* draw_canvas、draw_pixels：颜色等于 GW_COLOR_KEY 的像素当作透明 */
/* ABI 2.1，draw_image_ex、draw_canvas、draw_pixels 用：按目标的物理像素取样（倍数见下面的“画面模式”）。
 *   GW_DRAW_SUBPIXEL：x、y 是 16.16 的逻辑坐标，可以落在像素之间；最近的像素取样。
 *   GW_DRAW_SMOOTH：双线性取样，缩放、旋转后平滑，边缘按覆盖率半透明。x、y 仍是整数，除非同时写了 GW_DRAW_SUBPIXEL。
 * 两个都没写、源和目标的倍数都是 1 时和原来一样；目标的倍数大于 1 时，每个逻辑像素取一次样，画成一整块。
 * 源（高清的画布）的倍数大于 1 时总是按物理像素取样。 */
#define GW_DRAW_SUBPIXEL (1u << 4)
#define GW_DRAW_SMOOTH   (1u << 5)
#define GW_COLOR_KEY  ((gw_color)0xFF00FF) /* 品红：画布、像素块里当作透明的颜色（经典档的画布上比较的是截成 RGB565 后的值） */

#define GW_GRADIENT_HORIZONTAL (1u << 0) /* fill_gradient：从左到右变化；不写是从上到下 */
#define GW_GRADIENT_DITHER     (1u << 1) /* fill_gradient：4×4 有序抖动，减轻经典档 RGB565 的色带；现代档不需要，忽略 */

/* 瓦片层的格子（draw_tile_layer 的 map，每格 16 位）：低 12 位 n 表示画瓦片图的第 n-1 帧，0 是空；另有翻转位。 */
#define GW_TILE_INDEX  0x0FFFu
#define GW_TILE_FLIP_X 0x1000u
#define GW_TILE_FLIP_Y 0x2000u
#define GW_TILES_WRAP  (1u << 0) /* draw_tile_layer：地图在两个方向上无限重复（循环卷动的背景） */

/* draw_tile_layer 的参数。全部填 0 再设 size、tiles、map、map_w、map_h，就是从目标的左上角起画整张地图。 */
typedef struct gw_tile_layer {
    uint32_t size;             /* sizeof(gw_tile_layer)；以后新的参数加在末尾 */
    gw_handle tiles;           /* 瓦片图：每帧一块瓦片，瓦片的大小就是一帧的大小 */
    const uint16_t *map;       /* map_w × map_h 个格子，按行存放 */
    uint16_t map_w, map_h;
    gw_rect dest;              /* 画在目标的这个矩形里（受绘制原点影响）；w 或 h 为 0 表示整个目标 */
    int32_t scroll_x, scroll_y;/* dest 左上角对着地图上的哪个像素（卷动） */
    const int16_t *line_scroll;/* 可选：dest 的每一行再加的横向偏移（dest.h 个），做波浪、视差、透视地面；NULL 表示没有 */
    uint32_t flags;            /* GW_TILES_WRAP */
} gw_tile_layer;

#define GW_BLEND_NONE  0u /* 直接覆盖 */
#define GW_BLEND_ALPHA 1u /* 半透明 */
#define GW_BLEND_ADD   2u /* 加亮（发光、火花） */
#define GW_BLEND_MULTIPLY 3u /* 相乘（变暗、光照遮罩、染色）：白色不变，黑色变黑 */

typedef struct gw_image_info {
    uint16_t width, height; /* 一帧的大小 */
    uint16_t frames;
    uint16_t reserved;
} gw_image_info;

/* draw_image_ex 的参数。全部填 0 再设 size、x、y，就和 draw_image 一样画整帧。
 * 画法：从帧里取出 src 这一块，按 flags 翻转；块里的 (origin_x, origin_y) 这一点画在屏幕的 (x, y)，
 * 先绕这一点缩放，再绕它旋转。旋转缩放时按最近的像素取样，不做平滑。 */
typedef struct gw_image_draw {
    uint32_t size;              /* sizeof(gw_image_draw)；以后新的参数加在末尾 */
    int32_t  x, y;              /* 原点在屏幕上的位置 */
    gw_rect  src;               /* 只画帧里的这一块；w 或 h 为 0 表示整帧 */
    int16_t  origin_x, origin_y;/* 原点在这一块里的位置（像素的左上角），(0, 0) 是块的左上角 */
    gw_fixed scale_x, scale_y;  /* 16.16 的缩放倍数；0 表示不缩放（1.0），负数是镜像。小于 1/256 的不画，最大 256 */
    int32_t  angle;             /* 旋转角度，一圈 4096，与 gw_sin / gw_cos 一致：原来朝右的图像转过后朝向
                                 * (gw_cos(angle), gw_sin(angle))，在屏幕上（y 向下）是顺时针 */
    uint32_t flags;             /* GW_FLIP_X、GW_FLIP_Y、GW_DRAW_TINT */
    gw_color tint;              /* GW_DRAW_TINT 用的颜色 */
} gw_image_draw;

/* ---- 画面模式（ABI 2.1，docs/sdk-and-abi.md 的“档位”） ----
 * 游戏在 game.json 的 "screens" 里声明自己做了哪几层，系统取这台设备能用的最高一层（玩家可以在系统菜单里改成像素），
 * 游戏用 gw_info(GW_INFO_SCREEN_MODE) 读到它。模式只在开局时和系统菜单关闭后变（先换模式，再发 GW_EVENT_MENU_CLOSED），
 * 变了以后屏幕的大小（gw_width()、gw_height()）和倍数跟着变，屏幕上原来的画面按新的大小放大或缩小后保留。
 * 每个绘制目标（屏幕、画布）都有一个倍数：一个逻辑像素占几×几个物理像素。坐标、大小、裁剪区和绘制原点都是逻辑的，
 * 渲染器按目标的倍数换成物理像素。
 *   GW_SCREEN_PIXEL：一般，默认。屏幕是 gw_width() × 240，倍数 1，显示时整数放大。
 *   GW_SCREEN_HD：高清。屏幕的逻辑大小不变，按屏幕的物理像素画。倍数是屏幕高 ÷ 240（宽度放不下时是屏幕宽 ÷ 画面宽），
 *     可以是小数（ABI 2.5，GW_INFO_SCALE；1080 行的屏是 4.5）：逻辑坐标 v 落在物理像素 round(v × 倍数) 的边上。
 *     原来的绘制每个逻辑像素画成一整块（小数倍数时块一宽一窄，相邻的不留缝）；fill_shape、GW_DRAW_SUBPIXEL、
 *     GW_DRAW_SMOOTH、高清的画布按物理像素画，所以可以一样一样地换成高清的画法。
 *   GW_SCREEN_NATIVE：原生，按屏幕的比例另排的一版（ABI 2.16）。屏幕是这一档的画布：4:3 是 640×480，3:2 是 720×480，
 *     16:9 是 853×480（GW_NATIVE_HEIGHT 高），游戏按宽度分三种排版；倍数是画布放大到屏幕的倍数（不小于 1，可以是小数，
 *     GW_INFO_SCALE），画法同高清，放不满的部分留黑边。系统在游戏做了的档（game.json 的 "screens"）里取占屏幕最多的一档，
 *     画布放不进屏幕的档不用（docs/sdk-and-abi.md 的“原生按屏幕比例排版”）。
 * 高清图像（ABI 2.2，素材 NAME@2x.png，gwa.h 的 GWA_IMAGE_RGBA_MAGIC）的大小是逻辑的（image_info 照常），总按物理像素取样，
 * 边缘按 alpha 平滑：在物理像素上放大画（目标的倍数乘这次画的缩放大于 1）时用本机密度的一份，否则用 1 倍的；
 * 它不能当瓦片地图、瓦片层和字体用（画不出来）。 */
#define GW_SCREEN_PIXEL  0u
#define GW_SCREEN_HD     1u
#define GW_SCREEN_NATIVE 2u

/* 原生模式的画布（ABI 2.16）：高都是 480，宽按比例。 */
#define GW_NATIVE_HEIGHT    480u
#define GW_NATIVE_WIDTH_4_3  640u
#define GW_NATIVE_WIDTH_3_2  720u
#define GW_NATIVE_WIDTH_16_9 853u

/* fill_shape 的形状。坐标都是 16.16 的逻辑坐标，受绘制原点影响。 */
#define GW_SHAPE_RECT     0u /* 圆角矩形：左上角 (x0, y0)，右下角 (x1, y1)，圆角半径 radius（0 是直角，最大取短边的一半） */
#define GW_SHAPE_CIRCLE   1u /* 圆：圆心 (x0, y0)，半径 radius */
#define GW_SHAPE_LINE     2u /* 线段：从 (x0, y0) 到 (x1, y1)，宽 2 × radius，两头是半圆 */
#define GW_SHAPE_TRIANGLE 3u /* 三角形：(x0, y0)、(x1, y1)、(x2, y2)，顶点顺序不限 */

/* fill_shape 的填充：单色，或两种颜色之间的渐变（颜色和透明度一起渐变，输出时加有序抖动，没有色带）。 */
#define GW_PAINT_SOLID  0u /* color0、fade0 */
#define GW_PAINT_LINEAR 1u /* 线性渐变：(gx0, gy0) 处是 color0、fade0，(gx1, gy1) 处是 color1、fade1，两端以外保持端点的值 */
#define GW_PAINT_RADIAL 2u /* 径向渐变：圆心 (gx0, gy0) 处是 color0、fade0，离圆心 gx1（半径）及更远处是 color1、fade1 */

/* 曲线：把 0 到 1 的进度 t 换成 0 到 1 的权重。 */
#define GW_CURVE_LINEAR   0u /* t */
#define GW_CURVE_SMOOTH   1u /* t²(3 − 2t)，两头平缓 */
#define GW_CURVE_EASE_OUT 2u /* 1 − (1 − t)²，先快后慢 */
#define GW_CURVE_EASE_IN  3u /* t²，先慢后快 */

/* fill_shape 的参数。全部填 0 再设 size、kind、坐标和颜色，就是一个黑色、不透明、边缘抗锯齿的实心形状。
 * 每个物理像素按它的中心到形状边界的距离算覆盖率：
 *   feather 为 0：边界两侧各半个物理像素内线性过渡（抗锯齿）；
 *   feather 大于 0：从边界往里 feather 这么宽的一圈由 0 过渡到完全覆盖，按 edge_curve 的曲线（柔边；圆的 feather
 *     等于半径时是一团中间最亮、向外淡出的光）。
 *   stroke 大于 0 时只画边界往里 stroke 这么宽的一圈（边框），里外两侧都按上面的规则过渡。
 * 颜色由 paint 给出，按 paint_curve 的曲线插值；这个像素的透明度 = 覆盖率 × (255 − fade) / 255，再按当前的混合方式和
 * 不透明度画（GW_BLEND_NONE 时按透明度盖上去，完全覆盖、不透明的像素直接写）。 */
typedef struct gw_shape {
    uint32_t size;          /* sizeof(gw_shape)；以后新的参数加在末尾 */
    uint8_t  kind;          /* GW_SHAPE_* */
    uint8_t  paint;         /* GW_PAINT_* */
    uint8_t  edge_curve;    /* 柔边的曲线（GW_CURVE_*） */
    uint8_t  paint_curve;   /* 渐变的曲线（GW_CURVE_*） */
    gw_fixed x0, y0, x1, y1, x2, y2;
    gw_fixed radius;
    gw_fixed stroke;        /* 0：填满；大于 0：只画这么宽的边框 */
    gw_fixed feather;       /* 柔边的宽度；0：一个物理像素的抗锯齿 */
    gw_color color0, color1;
    uint8_t  fade0, fade1;  /* 透明度：0 不透明，255 全透明（全部填 0 就是不透明） */
    uint8_t  reserved[2];
    gw_fixed gx0, gy0, gx1, gy1; /* 渐变的位置（见 GW_PAINT_*） */
} gw_shape;

/* draw_text_ex 的参数。全部填 0 再设 size、x、y、color，就是不带阴影和描边的文字。 */
#define GW_TEXT_SHADOW  0x1u /* 先在 (shadow_x, shadow_y) 处用 shadow 的颜色画一遍（有描边时连描边一起） */
#define GW_TEXT_OUTLINE 0x2u /* 每个字形外面描一圈 outline 的颜色 */
typedef struct gw_text_draw {
    uint32_t size;          /* sizeof(gw_text_draw)；以后新的参数加在末尾 */
    gw_fixed x, y;          /* 第一行行顶的左端，16.16 的逻辑坐标，受绘制原点影响 */
    gw_color color;
    uint32_t flags;         /* GW_TEXT_SHADOW、GW_TEXT_OUTLINE */
    gw_color shadow;        /* 阴影的颜色 */
    gw_fixed shadow_x, shadow_y; /* 阴影相对文字的偏移（16.16 的逻辑像素）；都是 0 时是 (1, 1) */
    gw_color outline;       /* 描边的颜色 */
    gw_fixed outline_width; /* 描边的宽度（16.16 的逻辑像素）；0 时是 1。按目标的倍数换成物理像素、四舍五入，
                             * 1 到 8 个物理像素：字形外面这么远以内的像素取附近覆盖率的最大值 */
} gw_text_draw;

typedef struct gw_gfx_api {
    uint32_t size;
    void (*clear)(gw_color color);
    void (*fill_rect)(gw_rect rect, gw_color color);
    void (*set_clip)(gw_rect rect);
    /* 调色板：256 色，0 号色透明。 */
    void (*set_palette)(const gw_color *colors, uint32_t first, uint32_t count);
    /* 画索引图（精灵或瓦片）中的一帧，(x, y) 是左上角。0 号色透明。flags 见 GW_FLIP_*。 */
    void (*draw_image)(gw_handle image, uint32_t frame, int32_t x, int32_t y, uint32_t flags);
    /* 画 ASCII 文字，背景透明，'\n' 换行。font 为 0 时用系统字体（GW_FONT_*），GW_FONT_LARGE 是大号的系统字体。
     * font 是字体资源（gwa.h 的 GWA_TYPE_FONT）时，text 按 UTF-8 解码，每个字符按它自己的宽度前进；
     * 字体里没有的字符画一个空心框；不合法的 UTF-8 字节按一个没有的字符处理。
     * font 是图像资源时用它当等宽字体：字符 c 画第 c - first_char 帧（见 gwa.h），
     * 帧里非 0 的像素都画成 color；每个字符前进一帧的宽度，'\n' 下移一帧的高度；字体里没有的字符只前进不画。
     * font 不是有效的图像时用系统字体。
     * font 是平滑字（ABI 2.3，gwa.h 的 GWA_TYPE_TFONT）时和 draw_text_ex 一样画，(x, y) 是第一行行顶的左端。 */
    void (*draw_text)(gw_handle font, int32_t x, int32_t y, const char *text, gw_color color);
    /* 画瓦片地图：map 有 map_w × map_h 个字节，按行存放；值为 0 表示空，值 n 画 tiles 的第 n-1 帧。
     * 每块瓦片的大小等于 tiles 一帧的大小，(x, y) 是地图左上角。 */
    void (*draw_tiles)(gw_handle tiles, const uint8_t *map, uint32_t map_w, uint32_t map_h,
                       int32_t x, int32_t y);

    /* 绘制原点：之后每个绘制操作的坐标都加上 (x, y)，用来做镜头和震屏。clear 和裁剪区不受影响（裁剪区始终是屏幕坐标）。
     * 默认 (0, 0)；游戏启动时复位，之后一直保持到下一次设置。 */
    void (*set_origin)(int32_t x, int32_t y);
    /* 混合方式（GW_BLEND_*）和不透明度 alpha（0–255）：对之后的矩形、图元、图像、瓦片和文字生效，clear 不受影响。
     * 红、绿、蓝各自计算。经典档在 RGB565 的分量上算，不透明度换算成 0..32 的权重 a = (alpha + 4) >> 3：
     *   GW_BLEND_ALPHA：(新颜色 × a + 原来的颜色 × (32 − a)) >> 5
     *   GW_BLEND_ADD：  原来的颜色 + ((新颜色 × a) >> 5)，超出最大值时取最大值
     *   GW_BLEND_MULTIPLY：先算积 m = (原来的颜色 × (新颜色 + 1)) >> 5（绿是 >> 6），
     *                  再 (m × a + 原来的颜色 × (32 − a)) >> 5
     * 现代档在 8 位分量上算，权重 a = alpha + (alpha >> 7)（0..256），公式同上，把 32 换成 256、>> 5 换成 >> 8，
     * 相乘的积是 (原来的颜色 × (新颜色 + 1)) >> 8。
     * 默认 GW_BLEND_NONE（直接覆盖，alpha 不起作用）；游戏启动时复位，之后一直保持到下一次设置。 */
    void (*set_blend)(uint32_t mode, uint32_t alpha);
    /* 线段，1 像素宽，两个端点都画。 */
    void (*draw_line)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, gw_color color);
    /* 矩形框，1 像素宽，画在 rect 的最外一圈像素上。 */
    void (*draw_rect)(gw_rect rect, gw_color color);
    /* 圆：圆心是像素 (cx, cy)，半径 r 个像素（直径 2r + 1；r 为 0 是一个点，负数不画）。fill 非 0 时填满，否则只画圆周。 */
    void (*draw_circle)(int32_t cx, int32_t cy, int32_t r, gw_color color, uint32_t fill);
    /* 实心三角形。顶点是像素的左上角，像素中心落在三角形里的才画；共用一条边的两个三角形不会重画也不会漏画。 */
    void (*fill_triangle)(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t x2, int32_t y2, gw_color color);
    /* 查询图像一帧的宽、高和帧数。成功返回 0；image 不是有效的图像时返回 -1，info 不变。 */
    int32_t (*image_info)(gw_handle image, gw_image_info *info);
    /* 按 draw 里的参数画图像的一帧：只画一部分、缩放、旋转、翻转、染成一种颜色（见 gw_image_draw）。 */
    void (*draw_image_ex)(gw_handle image, uint32_t frame, const gw_image_draw *draw);

    /* 离屏画布：绘制目标，像素格式和屏幕相同（经典档 RGB565，现代档 32 位），
     * 从游戏的堆里分配 8 + width × height × 每像素字节数（2 或 4，按 8 向上取整）字节。
     * 新建时是全黑的；失败（大小不对、堆不够、已有 16 个）返回 0。画布句柄不是资源句柄，只能用在下面几个函数里。
     * 用途：把不常变的背景画一次反复用，或者先画进画布再整块半透明、缩放、旋转地画出来。游戏读不回它的像素。 */
    gw_handle (*canvas_create)(uint32_t width, uint32_t height);
    void (*canvas_free)(gw_handle canvas);
    /* 之后的绘制画进这块画布（0 是屏幕）。切换时裁剪区复位成整个目标；绘制原点、混合方式和调色板不变。
     * 每帧的 RENDER 结束时系统自动切回屏幕。不是有效画布的句柄当作 0。 */
    void (*set_target)(gw_handle canvas);
    /* 把画布画到当前目标上，参数和 draw_image_ex 相同（canvas 只有一帧；GW_DRAW_KEYED 时品红色透明）。
     * 画布不能画到它自己上面（这时什么都不画）。 */
    void (*draw_canvas)(gw_handle canvas, const gw_image_draw *draw);
    /* 把游戏自己算出的一块像素（width × height 个 gw_color，按行存放）画到当前目标上，参数和 draw_image_ex 相同。
     * 程序生成的纹理、等离子之类的效果用它；有 GPU 的设备上整块上传。 */
    void (*draw_pixels)(const gw_color *pixels, uint32_t width, uint32_t height, const gw_image_draw *draw);
    /* 渐变：从 from 到 to 填满 rect（GW_GRADIENT_*）。每一行（横向时每一列）的颜色按 8 位分量线性插值、四舍五入。
     * 经典档再截成 RGB565，GW_GRADIENT_DITHER 时截断前加 4×4 有序抖动的阈值（按目标上的坐标），两端的颜色可能差一级。 */
    void (*fill_gradient)(gw_rect rect, gw_color from, gw_color to, uint32_t flags);
    /* 画一层瓦片地图（见 gw_tile_layer）：16 位的格子带翻转，可以循环卷动，可以逐行横向偏移。
     * 0 号色透明；按当前的混合方式画。 */
    void (*draw_tile_layer)(const gw_tile_layer *layer);
    /* 文字用 font 画出来有多宽（最长的一行，像素），规则与 draw_text 相同。居中、右对齐、换行时量宽度用。
     * 平滑字是 text_width_ex 向上取整。 */
    int32_t (*text_width)(gw_handle font, const char *text);

    /* ---- ABI 2.1：高清的画法 ---- */
    /* 高清的离屏画布：逻辑大小 width × height，倍数是高于像素那一层画面的倍数（GW_INFO_SCALE），逻辑像素数不超过 853 × 480。倍数大于 1 时不占游戏的堆，
     * 从系统另一块 32MB 的内存里分配（不够时返回 0）；密度为 1 的设备（G&W）上和 canvas_create 一样从游戏的堆里分配。
     * 画进去的东西按物理像素保存；画到别的目标上时按物理像素取样（见 GW_DRAW_SMOOTH）。离屏合成、泛光用。 */
    gw_handle (*canvas_create_hd)(uint32_t width, uint32_t height);
    /* 画一个抗锯齿、可以有柔边和渐变的形状（见 gw_shape），按当前目标的物理像素画。 */
    void (*fill_shape)(const gw_shape *shape);
    /* 把画布整块模糊：横竖各做三次盒式模糊（近似高斯），半径 radius 是 16.16 的逻辑像素（按画布的倍数换成物理像素，
     * 四舍五入，最大 64 个物理像素；0 时不变）。边缘外按最边上的像素延伸。泛光：亮的部分画进一块小画布，模糊后
     * 用 GW_DRAW_SMOOTH 放大、加亮画回去。 */
    void (*canvas_blur)(gw_handle canvas, gw_fixed radius);

    /* ---- ABI 2.3：平滑字 ---- */
    /* 用平滑字（gwa.h 的 GWA_TYPE_TFONT）写 UTF-8 文字，可以带阴影和描边（见 gw_text_draw）。
     * 每个字符按自己的前进宽度（16.16 的逻辑像素，和密度无关）往右走，'\n' 回到行首、往下走一个行高；
     * 没有的字符画一个空心框。字形按目标的物理像素画：倍数是 d 时用 d 倍的字形，字体里没有 d 倍的就把 1 倍的
     * 每个像素放大成 d × d 块；原生模式和像素模式的倍数是 1。笔的位置换成物理像素时四舍五入。
     * 字形的每个像素按覆盖率和当前的混合方式、不透明度画（规则同 fill_shape）。
     * font 不是平滑字时按 draw_text 画：坐标取整，不画阴影和描边。 */
    void (*draw_text_ex)(gw_handle font, const char *text, const gw_text_draw *draw);
    /* 平滑字的文字最长一行有多宽（16.16 的逻辑像素）：前进宽度之和，各密度相同。
     * font 不是平滑字时是 text_width 乘 65536。 */
    gw_fixed (*text_width_ex)(gw_handle font, const char *text);
} gw_gfx_api;

/* 系统字体：等宽，每个字符占 6×8 像素（字形 5×7）。 */
#define GW_FONT_WIDTH  6
#define GW_FONT_HEIGHT 8
/* 系统的大号字体，等宽，每个字符占 12×16 像素（同样的字形平滑放大）。作为 draw_text 的 font 传入。 */
#define GW_FONT_LARGE        0xFFFF0001u
#define GW_FONT_LARGE_WIDTH  12
#define GW_FONT_LARGE_HEIGHT 16

typedef struct gw_input_api {
    uint32_t size;
    uint32_t (*held)(void);      /* 当前按住的按键 */
    uint32_t (*pressed)(void);   /* 本帧刚按下的按键 */
    uint32_t (*released)(void);  /* 本帧刚松开的按键 */
    /* ABI 2.12：震动。从这一帧起按 strength（0–255，0 是停）震 frames 帧，到了自己停；frames 最多 GW_RUMBLE_MAX_FRAMES，
     * 多的按它算。再调一次就换成新的强度和帧数。没有马达的设备、玩家在设置里关了震动时不起作用，调用前不用查询；
     * 打开系统菜单、休眠和退出游戏时系统把它停掉。只影响手感，不得影响游戏逻辑。要一直震（引擎、蓄力）就每帧再调一次。 */
    void (*rumble)(uint32_t strength, uint32_t frames);
    /* ABI 2.13：席位 seat（0–7）的逻辑按键，三种状态同上。对局（gw_match_api）里每个席位一份；单机时 0 号席位就是本机，
     * 其余是 0。held、pressed、released 总是 0 号席位的。对局中 START 位总是 0（START 归系统），CPU 和已离开的席位是 0。 */
    uint32_t (*seat_held)(uint32_t seat);
    uint32_t (*seat_pressed)(uint32_t seat);
    uint32_t (*seat_released)(uint32_t seat);
} gw_input_api;

#define GW_RUMBLE_MAX_FRAMES 120u /* 一次最多震 2 秒（60 帧每秒）：游戏忘了停也不会一直震 */

/* ---- 声音用的常量和参数（各项的用法见 gw_audio_api 里的说明） ---- */

#define GW_CHANNEL_AUTO 0xFFFFFFFFu /* play_sfx_ex：由系统挑一路空着的声道 */
#define GW_SOUND_LOOP   (1u << 0)   /* 循环播放，直到 stop */

/* play_sfx_ex 的参数。全部填 0 再设 size、channel、volume，就和 play_sfx 一样。 */
typedef struct gw_sfx {
    uint32_t size;     /* sizeof(gw_sfx)；以后新的参数加在末尾 */
    uint32_t channel;  /* 0–7，或 GW_CHANNEL_AUTO */
    uint32_t volume;   /* 0–255 */
    gw_fixed pitch;    /* 16.16 的播放速度：0 或 GW_FX_ONE 是原速，两倍高一个八度；范围 1/4 到 4，超出的按两端算 */
    int32_t  pan;      /* 声像：−255 最左，0 居中，255 最右。单声道的设备上不起作用 */
    uint32_t flags;    /* GW_SOUND_LOOP */
    uint32_t priority; /* GW_CHANNEL_AUTO 时用：声道都占着时，挤掉优先级不高于它的那些里最早开始的一路；
                        * 都比它高就不播。数越大越重要 */
} gw_sfx;

/* play_music_ex 的参数。全部填 0 再设 size，就是从头播放一遍。 */
typedef struct gw_music {
    uint32_t size;        /* sizeof(gw_music) */
    uint32_t flags;       /* GW_SOUND_LOOP：播完回到循环点（素材里标了循环点时是前奏之后，否则是开头） */
    uint32_t start_ms;    /* 从这个位置开始播（毫秒），向前取到最近的数据块边界（约 23 毫秒一块） */
    uint32_t fade_frames; /* 非 0：音量从 0 起，在这么多帧里升到当前的音乐音量 */
} gw_music;

typedef struct gw_audio_api {
    uint32_t size;
    /* 在 channel（0–7）播放音效；返回 0 表示成功。命令在帧边界生效。 */
    int32_t (*play_sfx)(gw_handle sound, uint32_t channel, uint32_t volume);
    void (*stop_sfx)(uint32_t channel);
    int32_t (*play_music)(gw_handle music, uint32_t loop);
    void (*stop_music)(void);
    void (*set_volume)(uint32_t volume); /* 游戏的总音量 0–255，音效和音乐都乘上它 */
    /* 音乐的音量 0–255（默认 255），对正在播放和之后播放的音乐都生效，在帧边界生效。 */
    void (*set_music_volume)(uint32_t volume);

    /* ---- 下面各项的“在不在播”“播到哪”都按发出的命令和帧数推算，不看实际混音的进度，
     * 所以同一份输入在任何设备上、回放时结果都相同，可以用在游戏逻辑里。 ---- */

    /* 按参数播放音效（见 gw_sfx）。返回用的声道 0–7；参数不对、声音无效或者没有可用的声道时返回 -1。 */
    int32_t (*play_sfx_ex)(gw_handle sound, const gw_sfx *sfx);
    /* 改一路正在播放的音效：音量 0–255 和播放速度（16.16，0 表示不改）。引擎声、蓄力声随状态变化时用。 */
    void (*set_sfx)(uint32_t channel, uint32_t volume, gw_fixed pitch);
    /* 这一路现在是不是还在播：循环的一直算在播，不循环的按长度和速度算到播完的那一帧。 */
    uint32_t (*sfx_playing)(uint32_t channel);
    /* 按参数播放音乐（见 gw_music）。返回 0 表示成功。 */
    int32_t (*play_music_ex)(gw_handle music, const gw_music *params);
    /* 暂停（非 0）或继续（0）音乐；继续时从原处接着播。 */
    void (*pause_music)(uint32_t paused);
    /* 音乐现在播到的位置（毫秒，从声音的开头算起；循环后回到循环点接着算）。没有音乐或者已经播完时是 0。
     * 是现在听得到的位置：减掉了设备从混音到出声的延迟（RG34XX 约 40 毫秒，各设备不同）。用来让画面跟着节拍动，
     * 不能影响游戏的状态。 */
    uint32_t (*music_position)(void);
    /* 音乐是不是在播（暂停着也算；不循环的播完后不算）。 */
    uint32_t (*music_playing)(void);
    /* 在 frames 帧里把音乐的音量从现在的值渐变到 volume（0–255），之后保持在 volume；frames 为 0 时立即改。
     * 淡出后停掉：fade_music(0, 30)，30 帧后 stop_music。 */
    void (*fade_music)(uint32_t volume, uint32_t frames);
} gw_audio_api;

typedef struct gw_assets_api {
    uint32_t size;
    /* 按名字从游戏包里打开资源，返回句柄；找不到返回 0。 */
    gw_handle (*open)(const char *name);
    /* 用完了：放掉图像和点阵字体在堆里的缓存，下次画到时再从存储卡读（那一帧会慢一点）。只用一次的大图（换关时贴进画布的
     * 背景）用完就放，堆就不会越占越多。音效、高清图像和平滑字的缓存不放；从没缓存过的什么也不做。0.2.26 以前的系统上
     * 什么也不做（游戏照常能玩，只是不省堆）。 */
    void (*close)(gw_handle asset);
    /* 读原始数据：从 offset 开始最多读 len 字节，返回实际读到的字节数，出错返回负数。 */
    int32_t (*read)(gw_handle asset, uint32_t offset, void *buf, uint32_t len);
    uint32_t (*length)(gw_handle asset);
    /* 现在就把图像或音效读进内存。不调用时，资源在第一次画或第一次播放的那一帧才从存储卡读，那一帧会变慢。
     * 占用的堆和第一次用到时一样。成功（或者这种资源不需要预加载：音乐、调色板、数据）返回 0；
     * 句柄无效、堆不够或数据不合法返回 -1。 */
    int32_t (*preload)(gw_handle asset);
} gw_assets_api;

typedef struct gw_storage_api {
    uint32_t size;
    /* 读写游戏自己的存档（A/B 双槽由系统处理）。返回字节数，出错返回负数。 */
    int32_t (*load)(uint32_t slot, void *buf, uint32_t len);
    int32_t (*save)(uint32_t slot, const void *buf, uint32_t len);
} gw_storage_api;

typedef struct gw_time_api {
    uint32_t size;
    uint32_t (*frame)(void);           /* 从 INIT 开始的帧数 */
    uint32_t (*random)(void);          /* 系统给出种子的确定性随机数 */
    uint32_t (*seed)(void);            /* 本次运行的种子，用于录制 */
} gw_time_api;

typedef struct gw_mem_api {
    uint32_t size;
    void *(*alloc)(uint32_t bytes);
    void (*free)(void *ptr);
    uint32_t (*heap_free)(void);       /* 剩余堆空间 */
} gw_mem_api;

/* ---- 机身和按键的样子（ABI 2.4，sys->layout） ----
 * 机型专属版画“按哪个键”的提示图、按键说明用。机身正面朝人，原点在机身外框的左上角，单位 0.1 毫米，
 * 按实物照片量出，误差约 2 毫米，只用来画示意图。只列游戏读得到的键，系统的键（GAME、MENU、电源）不列。
 * 肩键画在顶边上：y 为负，(x, y, w, h) 是从正面看伸出顶边的那一截。和 sys->device 一样只能影响画什么。
 * 按比例缩小后小键（START、SELECT 只有 4 毫米左右）放不下字，键名写在键的外面。 */
#define GW_KEY_DPAD     1u /* 十字键：一项代表四个方向，button 是四个方向键的位或，w、h 是整个十字的外框 */
#define GW_KEY_ROUND    2u /* 圆键，w = h 是直径 */
#define GW_KEY_PILL     3u /* 胶囊形的小键（START、SELECT）；w、h 是外框，圆头的半径是 h / 2 */
#define GW_KEY_SHOULDER 4u /* 肩键（从机身顶边伸出来） */

typedef struct gw_key {
    uint32_t button;  /* GW_BUTTON_*（十字键见 GW_KEY_DPAD） */
    const char *name; /* 机身上印的字，例如 RG34XX 的 L1 印的是 "L"；没印字的键是通常的叫法 */
    uint8_t kind;     /* GW_KEY_* */
    int16_t x, y;     /* 中心 */
    uint16_t w, h;    /* 外框大小 */
} gw_key;

typedef struct gw_layout {
    uint16_t width, height;     /* 机身外框 */
    uint16_t radius;            /* 外框四角的圆角半径 */
    int16_t screen_x, screen_y; /* 屏幕显示区的左上角 */
    uint16_t screen_w, screen_h;
    uint32_t key_count;
    const gw_key *keys; /* key_count 项 */
} gw_layout;

typedef struct gw_sys_api {
    uint32_t size;
    void (*request_exit)(void);
    /* 画面的宽和高（逻辑像素）：经典档是 320×240；现代档高 240，宽度由设备在 240 到 427 之间给出；
     * 原生模式（GW_SCREEN_NATIVE）下是这一档的画布（640、720 或 853 × 480）。只在换画面模式时变。
     * 宽和高只能影响画什么，不能影响玩法（见 docs/sdk-and-abi.md 的“档位”）。 */
    uint32_t (*screen_width)(void);
    uint32_t (*screen_height)(void);
    uint32_t (*buttons_available)(void); /* 本平台有哪些逻辑按键 */
    /* 按编号查询设备的一项能力（GW_INFO_*），不认识的编号返回 0。
     * 查询结果只能用来决定画什么、播什么，不得影响游戏逻辑：同一份输入在所有设备上的状态必须相同。 */
    uint32_t (*info)(uint32_t key);
    /* ABI 2.1：这是哪一款设备，设备描述的 id（"rg34xx"、"gnw-zelda"；libretro 核心认不出设备时是 "libretro"）。
     * 机型专属版据此选布局和按键图；和 info 一样只能影响画什么。 */
    const char *(*device)(void);
    /* ABI 2.4：机身和按键的样子（gw_layout）；不知道机身是什么样的设备（libretro 核心）返回 NULL。 */
    const gw_layout *(*layout)(void);
    /* ABI 2.4：打开系统菜单（音量、亮度、退出）的那个键印的名字：G&W 是 "GAME"，RG34XX 是 "MENU"，libretro 核心是 "L3"。
     * 游戏的提示里写它，不要写死。 */
    const char *(*menu_key)(void);
} gw_sys_api;

/* 效果等级：1 是基础（MCU 掌机），2 是增强（Linux 掌机），以后的设备可以更高；游戏用“不低于”判断。 */
#define GW_INFO_EFFECTS 1u
/* 每帧的绘制预算（已按游戏的帧率换算：30 帧每秒的游戏是 60 帧时的两倍）。绘制量按操作覆盖的像素估算：
 * 不透明填充的一个物理像素是 1，别的画法按这台设备上实测的贵贱折算（RG34XX 上图像 2、半透明的图像 6、平滑的形状 4 起），
 * 每台设备一套权重。gw test 发现某一帧超过预算时报错，并列出那一帧最贵的几项。 */
#define GW_INFO_DRAW_BUDGET 2u
/* 上一帧的绘制量（单位同上）。粒子、特效可以据此自动减量，不超过预算。 */
#define GW_INFO_DRAW_LAST 3u
/* 正在录宣传视频时是 1（gw run --record 录制的那几帧），其余时候是 0；掌机上总是 0。
 * 演示模式这时不画“DEMO”“按任意键开始”之类的提示，视频里只有游戏画面。 */
#define GW_INFO_RECORDING 4u
/* ABI 2.1：密度，高清模式的倍数向上取整（挑素材、定线宽用）：G&W、经典档是 1，RG34XX 和 640×480 的 libretro 核心是 2，
 * 720 行的屏是 3，1080 行的屏是 5（倍数 4.5）。为 1 时没有高清模式。游戏能用原生模式时（ABI 2.16）是原生的倍数向上取整。 */
#define GW_INFO_DENSITY 5u
/* ABI 2.1：现在的画面模式（GW_SCREEN_*，见“画面模式”）。 */
#define GW_INFO_SCREEN_MODE 6u
/* ABI 2.5：高清模式的精确倍数，16.16（RG34XX 是 2.0，1080 行的屏是 4.5）；不能高清时是 1.0。
 * 游戏能用原生模式时（ABI 2.16）是原生画布放大到屏幕的倍数（RG34XX 是 1.0，1080 行的屏是 2.25），整局不变。 */
#define GW_INFO_SCALE 7u
/* ABI 2.7：系统的语言（GW_LANG_*），玩家在系统设置里选的（libretro 核心是 RetroArch 的语言）。游戏碰到不认识的编号、
 * 或者自己没做这种语言时按英文显示；旧系统不认识这个编号，返回 0，正好是英文。只能决定画什么字，不得影响游戏逻辑。 */
#define GW_INFO_LANGUAGE 8u
#define GW_LANG_EN      0u /* 英文 */
#define GW_LANG_ZH_HANS 1u /* 简体中文 */
/* ABI 2.15：现在能不能在线对战（docs/netplay.md 的“入口”）。对战游戏在开始菜单里放“在线对战”，按它决定这一项能不能选、
 * 不能时写什么原因（用游戏自己的话）。旧系统不认识这个编号，返回 0，正好是“这台不能联网”。只能决定画什么，不得影响游戏逻辑。 */
#define GW_INFO_ONLINE 9u
#define GW_ONLINE_NONE    0u /* 这台掌机不能联网对战（G&W、桌面的 gw run、gw test）：不显示这一项 */
#define GW_ONLINE_READY   1u /* 能：选了就调 gw_match_online */
#define GW_ONLINE_UNBOUND 2u /* 掌机还没绑定账号（对战要名字和战绩） */
#define GW_ONLINE_OFFLINE 3u /* 现在没联网 */

typedef struct gw_debug_api {
    uint32_t size;
    void (*log)(const char *text);
    uint32_t (*cycles)(void);          /* CPU 周期数（32 位回绕，G&W 是 DWT 计数，Linux 掌机按最高频率折算），桌面端返回 0 */
    /* 导出一段游戏状态供测试读取，key 是不超过 31 字节的名字，data 最多 256 字节。
     * 一个游戏最多 256 个键，全部导出值合计不超过 16KB；放不下的被丢掉，gw test 报错并指出是哪个键。 */
    void (*export_state)(const char *key, const void *data, uint32_t len);
} gw_debug_api;

/* ---- 纪录（ABI 2.8，records） ----
 * 个人最佳、要追的线和成就，规则见 docs/records.md。游戏在 game.json 的 records 里声明上榜的模式和成就，
 * mode、achievement 是声明里的下标（从 0 数）。个人最佳和成就由系统存在卡上（存档目录里的槽 4），和存档一样
 * 录进输入录制，重放时结果相同。线画在哪、怎么画由游戏决定，颜色和标签用这里给的；超过一条线时游戏自己放庆祝。 */
#define GW_LINE_BEST  1u /* 个人最佳：金色，图标是星 */
#define GW_LINE_WORLD 2u /* 全球纪录：冰蓝，图标是皇冠 */
#define GW_LINE_RIVAL 3u /* 挑战房间里的目标，或 24 小时内超过你的人：珊瑚色，图标是他的像素头像 */

#define GW_RECORD_NEW_BEST 1u /* submit 的结果：刷新了个人最佳（这个模式第一次有成绩也算） */

typedef struct gw_record_line {
    uint32_t kind;   /* GW_LINE_* */
    int32_t value;   /* 成绩，和上报的是同一种数 */
    gw_color color;  /* 线和标签的颜色 */
    uint32_t avatar; /* GW_LINE_RIVAL：那个人的像素头像种子；其余为 0 */
    char label[16];  /* 标签上的字，按清单的显示方式写好，只有 ASCII："58"、"182,400"、"1:02.33"、"S4 182" */
} gw_record_line;

typedef struct gw_records_api {
    uint32_t size;
    /* 一局开始：这一局玩的是哪个模式。 */
    void (*begin)(uint32_t mode);
    /* 一局结束，上报成绩：一个整数，越大越好还是越小越好、怎么显示由清单定。显示成时间的是帧数；
     * 段位加数字的是 段位下标 × 65536 + 数字。每次 begin 之后只收一次，模式要和 begin 的相同。
     * 返回 GW_RECORD_* 的位；模式不对、没有 begin、已经报过、成绩小于 0 或超过上限时返回 -1，不记。
     * 练习、自定义规则这类比不出高下的局不要报。 */
    int32_t (*submit)(uint32_t mode, int32_t score);
    /* 这个模式现在的线：先是个人最佳，再是要追的那条，最多写 max 条进 out，返回写了几条。
     * 还没有成绩时没有金线；离线时和 G&W 上没有要追的线。 */
    uint32_t (*lines)(uint32_t mode, gw_record_line *out, uint32_t max);
    /* 解锁成就：这次解锁返回 1，之前已经解锁返回 0，下标不对返回 -1。 */
    int32_t (*unlock)(uint32_t achievement);
    /* 成就解锁了没有：解锁了返回 1，没有返回 0，下标不对返回 -1。 */
    int32_t (*unlocked)(uint32_t achievement);
    /* ABI 2.11：今天（UTC）是 1970-01-01 起的第几天，每日一局（清单里 daily 的模式）拿它定种子，同一天全世界一样；
     * 游戏开始时定下，玩到过了零点也不变，录进输入录制。不知道日期时（G&W，掌机的时钟没对过）返回 0，这时不要提供每日一局。 */
    uint32_t (*today)(void);
} gw_records_api;

/* ---- 对局（ABI 2.13，match） ----
 * 多人对局：几个席位、各属哪队、真人还是 CPU，每帧读各席位的按键（input 的 seat_held 等）。规则见 docs/netplay.md 的
 * “多人输入的 ABI”。游戏看到的东西和联网无关；不是对局时 info 返回 0，游戏照旧自己安排席位。 */
#define GW_MAX_SEATS  8u
#define GW_SEAT_DATA  16u /* 每个席位带进局的数据最多这么多字节 */
#define GW_SEAT_HUMAN 0u
#define GW_SEAT_CPU   1u  /* 没凑满由 CPU 补的席位：按键总是 0，由游戏的 AI 代打 */
#define GW_SEAT_LEFT  2u  /* 真人断线或退出了（收到 GW_EVENT_SEAT_LEFT 之后），同样交给 CPU */
#define GW_MATCH_ONLINE 1u /* gw_match.flags：联网对局（START 归系统，游戏不要提示“START 暂停”） */
#define GW_MAX_TEAMS  4u

typedef struct gw_match {
    uint32_t size;   /* 调用 info 之前填 sizeof(gw_match)；以后加的内容放在末尾 */
    uint8_t mode;    /* game.json 里 netplay.modes 的下标 */
    uint8_t seats;   /* 席位数，1–8 */
    uint8_t me;      /* 本机的席位：只能用来决定画什么（镜头跟谁、状态栏显示谁），逻辑不得读它 */
    uint8_t flags;   /* GW_MATCH_* */
    uint8_t team[GW_MAX_SEATS];                 /* 每个席位属于哪一队，从 0 起 */
    uint8_t kind[GW_MAX_SEATS];                 /* GW_SEAT_*；整局只会从 HUMAN 变成 LEFT */
    uint8_t data[GW_MAX_SEATS][GW_SEAT_DATA];   /* 各席位带进局的数据（set_seat_data 写下的），不足的补 0 */
    char name[GW_MAX_SEATS][24];                /* 玩家的名字，UTF-8，NUL 补齐；CPU 是空的。只用来显示 */
} gw_match;

typedef struct gw_match_result {
    uint32_t size;   /* sizeof(gw_match_result) */
    uint8_t place[GW_MAX_TEAMS]; /* 每队的名次，从 1 起；名次相同就是平（1 对 1 平局两队都是 1） */
    uint32_t cleared; /* 合作模式：通关了是 1 */
    int32_t score;    /* 合作模式：分数（一局连打几关时是总分） */
} gw_match_result;

typedef struct gw_match_api {
    uint32_t size;
    /* 这是一局对局时填好 out（out->size 先填 sizeof(gw_match)）并返回 1；普通的单机返回 0。 */
    uint32_t (*info)(gw_match *out);
    /* 一局结束，报结果：分出胜负就调（之前最多演 3 秒结束画面，不等任何人按键），只认第一次；系统接着显示结果页
     * （再来一局或离开），游戏不画自己的联网结果选项。 */
    void (*end)(const gw_match_result *result);
    /* 单机时写下这位玩家要带进对局的数据（最多 GW_SEAT_DATA 字节，比如解锁到第几关）。系统存在存档目录的槽 5，
     * 进对局时发给所有人。成功返回 0；太长、对局中调用返回 -1。 */
    int32_t (*set_seat_data)(const void *data, uint32_t len);
    /* 交出参与逻辑的状态：在 UPDATE 末尾调，一块连续内存，不放指针，填充字节也要确定（整块先清零再赋值）。
     * 系统每 30 帧算一次哈希，各端比对；其余帧直接返回。不是对局时什么也不做。 */
    void (*check)(const void *state, uint32_t len);
    /* ABI 2.15：单机时，玩家在游戏的开始菜单里选了“在线对战”：请系统为联网段的第 mode 个模式找人。返回 0 表示系统接下了：
     * 这一帧之后游戏照常收到 EXIT_REQUESTED、SHUTDOWN 退出，系统显示匹配和房间的界面，打完（或者玩家不找了）再启动这款游戏，
     * 回到它的开始菜单。现在不能在线（见 GW_INFO_ONLINE）、对局中调用或者 mode 不对时返回 -1，什么也不做。 */
    int32_t (*online)(uint32_t mode);
} gw_match_api;

/* ---- 顶层函数表 ---- */

typedef struct gw_api {
    uint16_t abi_major;
    uint16_t abi_minor;
    uint32_t size;
    const gw_gfx_api *gfx;
    const gw_input_api *input;
    const gw_audio_api *audio;
    const gw_assets_api *assets;
    const gw_storage_api *storage;
    const gw_time_api *time;
    const gw_mem_api *mem;
    const gw_sys_api *sys;
    const gw_debug_api *debug;
    const gw_records_api *records; /* ABI 2.8 */
    const gw_match_api *match;     /* ABI 2.13 */
} gw_api;

/* 游戏的唯一入口。返回 0 表示正常，非 0 表示出错。 */
typedef int32_t (*gw_main_fn)(const gw_api *api, gw_event ev, uint32_t arg);
int32_t gw_main(const gw_api *api, gw_event ev, uint32_t arg);

/* ---- 布局检查 ---- */

GW_STATIC_ASSERT(sizeof(gw_rect) == 8, "gw_rect layout");
GW_STATIC_ASSERT(sizeof(gw_image_info) == 8, "gw_image_info layout");
GW_STATIC_ASSERT(sizeof(gw_image_draw) == 44, "gw_image_draw layout");
GW_STATIC_ASSERT(sizeof(gw_sfx) == 28, "gw_sfx layout");
GW_STATIC_ASSERT(sizeof(gw_music) == 16, "gw_music layout");
GW_STATIC_ASSERT(sizeof(gw_shape) == 72, "gw_shape layout");
GW_STATIC_ASSERT(sizeof(gw_text_draw) == 40, "gw_text_draw layout");
GW_STATIC_ASSERT(offsetof(gw_shape, gx0) == 56, "gw_shape.gx0 offset");
GW_STATIC_ASSERT(offsetof(gw_api, size) == 4, "gw_api header layout");
GW_STATIC_ASSERT(sizeof(gw_record_line) == 32, "gw_record_line layout");
GW_STATIC_ASSERT(sizeof(gw_match) == 344, "gw_match layout");
GW_STATIC_ASSERT(offsetof(gw_match, data) == 24, "gw_match.data offset");
GW_STATIC_ASSERT(sizeof(gw_match_result) == 16, "gw_match_result layout");

#if GW_TARGET_ILP32
GW_STATIC_ASSERT(sizeof(gw_api) == 52, "gw_api layout");
GW_STATIC_ASSERT(offsetof(gw_api, gfx) == 8, "gw_api.gfx offset");
GW_STATIC_ASSERT(offsetof(gw_api, debug) == 40, "gw_api.debug offset");
GW_STATIC_ASSERT(sizeof(gw_gfx_api) == 116, "gw_gfx_api layout");
GW_STATIC_ASSERT(sizeof(gw_tile_layer) == 40, "gw_tile_layer layout");
GW_STATIC_ASSERT(sizeof(gw_input_api) == 32, "gw_input_api layout");
GW_STATIC_ASSERT(sizeof(gw_audio_api) == 60, "gw_audio_api layout");
GW_STATIC_ASSERT(sizeof(gw_assets_api) == 24, "gw_assets_api layout");
GW_STATIC_ASSERT(sizeof(gw_storage_api) == 12, "gw_storage_api layout");
GW_STATIC_ASSERT(sizeof(gw_time_api) == 16, "gw_time_api layout");
GW_STATIC_ASSERT(sizeof(gw_mem_api) == 16, "gw_mem_api layout");
GW_STATIC_ASSERT(sizeof(gw_sys_api) == 36, "gw_sys_api layout");
GW_STATIC_ASSERT(sizeof(gw_key) == 20, "gw_key layout");
GW_STATIC_ASSERT(sizeof(gw_layout) == 24, "gw_layout layout");
GW_STATIC_ASSERT(sizeof(gw_debug_api) == 16, "gw_debug_api layout");
GW_STATIC_ASSERT(sizeof(gw_records_api) == 28, "gw_records_api layout");
GW_STATIC_ASSERT(sizeof(gw_match_api) == 24, "gw_match_api layout");
#endif

GW_EXTERN_C_END

#endif
