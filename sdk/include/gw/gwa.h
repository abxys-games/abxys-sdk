/* 游戏包资源的二进制格式。各资源头的 magic 区分类型，以后只追加新类型或在保留字段里扩展。由 gw pack 生成，Host Runtime 和固件用 sdk/src/core 解析。
 * 所有整数都是小端；每个资源的起始位置按 4 字节对齐。游戏一般不需要直接读这些结构。 */
#ifndef GW_GWA_H
#define GW_GWA_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

/* 资源目录：游戏包的资源段（以及桌面运行时读的资源文件）以它开头，后面紧跟 count 个条目，
 * 条目按名字的字节序排好。offset 从资源段开头算起，每个资源按 4 字节对齐。 */
#define GWA_DIR_MAGIC  0x53415747u /* "GWAS" */
#define GWA_NAME_LEN   24u         /* 资源名，NUL 补齐，最长 23 字节 */
#define GWA_TYPE_IMAGE   1u
#define GWA_TYPE_PALETTE 2u
#define GWA_TYPE_SOUND   3u
#define GWA_TYPE_DATA    4u        /* 原样复制的数据文件，游戏用 assets->read 读取 */
#define GWA_TYPE_MAP     5u        /* 文本地图编出的瓦片地图，游戏用 assets->read 读取（SDK 工具库的 gw_map_load） */
#define GWA_TYPE_FONT    6u        /* 变宽、Unicode 的点阵字体，draw_text 的 font 用它 */
#define GWA_TYPE_TFONT   7u        /* 平滑字：TrueType 轮廓按密度画好的 8 位覆盖率字形，draw_text、draw_text_ex 的 font 用它 */
typedef struct gwa_dir {
    uint32_t magic;
    uint32_t count;
} gwa_dir;

typedef struct gwa_entry {
    char     name[GWA_NAME_LEN];
    uint32_t type;
    uint32_t offset;
    uint32_t size;
} gwa_entry;

/* 索引图（精灵、瓦片集、字体）：文件头之后是 frames 帧像素，每帧 height 行、每行 width 个字节，
 * 每个字节是调色板索引，0 表示透明。
 * 当作字体用（draw_text 的 font）时，第 i 帧是字符 first_char + i 的字形；first_char 为 0 表示从空格（32）开始。 */
#define GWA_IMAGE_MAGIC 0x4D495747u /* "GWIM" */
/* 自带调色板的索引图（PNG 素材编成这种）：文件头之后是 uint8_t colors（1–255）、uint8_t 每个颜色的字节数、
 * 两个保留字节、colors 个颜色（对应索引 1..colors），然后才是像素。颜色是游戏包的档位的原生格式（渲染器直接用）：
 * 经典档每个 2 字节（RGB565），现代档每个 4 字节（0x00RRGGBB）。画这张图时用它自己的颜色，不看系统的调色板，
 * 所以 set_palette 对它不起作用；像素里大于 colors 的索引不画。 */
#define GWA_IMAGE_PAL_MAGIC 0x50495747u /* "GWIP" */
typedef struct gwa_image {
    uint32_t magic;
    uint16_t width;
    uint16_t height;
    uint16_t frames;
    uint16_t first_char;
} gwa_image;

/* 高清图像（ABI 2.2，PNG 素材 NAME@2x.png 编成这种，见 docs/sdk-and-abi.md 的“高清按倍数画”）：文件头里 width、height 是一帧的
 * 逻辑大小，first_char 是 0；之后是 uint8_t count（1–8）、三个保留字节、count 个 gwa_image_variant（密度从 1 起、从小到大），
 * 然后是各份像素：密度 d 的一份是 frames 帧，每帧 (width × d) × (height × d) 个 0xAARRGGBB（直通 alpha，全透明的是 0）。
 * 系统只读 1 倍和本机密度的两份，按目标的倍数挑一份画（gw_api.h 的“画面模式”）。只在现代档的资源段里。 */
#define GWA_IMAGE_RGBA_MAGIC 0x41495747u /* "GWIA" */
typedef struct gwa_image_variant {
    uint8_t  density;
    uint8_t  reserved[3];
    uint32_t offset; /* 从资源的第一个字节算起 */
    uint32_t size;
} gwa_image_variant;

/* 瓦片地图：文件头之后是 width × height 个 16 位格子（按行存放，取值同 gw_api.h 的 GW_TILE_*），
 * 再是 objects 个物体（文本地图里标成 object 的字符：起点、金币、敌人……它们所在的格子是空的），按行的顺序。 */
#define GWA_MAP_MAGIC 0x504D5747u /* "GWMP" */
typedef struct gwa_map {
    uint32_t magic;
    uint16_t width;
    uint16_t height;
    uint16_t objects;
    uint16_t reserved;
} gwa_map;

typedef struct gwa_map_object {
    uint8_t  kind;     /* 文本地图里的字符 */
    uint8_t  reserved;
    uint16_t col, row;
} gwa_map_object;

/* 点阵字体：文件头之后是 glyphs 个 gwa_font_glyph（按码位从小到大），再是位图区。
 * 每个字形的位图有 height 行，每行 (width + 7) / 8 个字节，高位在左，1 是笔画。位图的左上角就是笔的位置，
 * 画完往右走 advance 个像素。字体里没有的字符画一个空心框（宽 missing − 1），往右走 missing。 */
#define GWA_FONT_MAGIC 0x4E465747u /* "GWFN" */
typedef struct gwa_font {
    uint32_t magic;
    uint16_t height;   /* 行高：位图的高度，'\n' 往下走这么多 */
    uint16_t glyphs;
    uint16_t missing;  /* 没有的字符往右走的宽度 */
    uint16_t reserved;
} gwa_font;

typedef struct gwa_font_glyph {
    uint32_t code;     /* Unicode 码位 */
    uint32_t offset;   /* 位图在位图区里的位置 */
    uint8_t  width;    /* 位图的宽度 */
    uint8_t  advance;
    uint16_t reserved;
} gwa_font_glyph;

/* 平滑字（ABI 2.3；ABI 2.6 改成存轮廓）：TrueType 字形由 gw pack 按字号画成 1 倍的 8 位覆盖率字形（tools/assets/aafont.go），
 * 现代档做了高清的游戏另外存字形的轮廓，高清模式下系统按本机的精确倍数现画（gw_render.c 的 gwr_tfont_raster，算法和
 * aafont.go 相同，整数倍时画出的字形和 gw pack 画的逐字节相同；docs/sdk-and-abi.md 的“平滑字存轮廓”）。
 * 文件头之后是 glyphs 个 gwa_tfont_char（按码位从小到大）。bitmap 是 1 倍那一块从文件开头算起的偏移：glyphs 个
 * gwa_tfont_glyph（和字符表一一对应），后面是位图，到 outline（没有轮廓时到文件末尾）为止，按 4 字节对齐。
 * outline 不为 0 时是轮廓那一块：glyphs 个 gwa_tfont_outline，后面是各字形的点（gwa_tfont_point），到文件末尾为止。
 * 系统先只读文件头和字符表（量宽度用），用到 1 倍字形或者轮廓时再读那一块。
 * 字号、行高、基线、前进宽度都是逻辑像素；1 倍字形的位图和偏移是物理像素（也就是逻辑像素）。 */
#define GWA_TFONT_MAGIC 0x32545747u /* "GWT2"（ABI 2.6 起；ABI 2.3–2.5 的 "GWTF" 是烤好各倍字形的旧格式，读到时当作不合法） */
typedef struct gwa_tfont {
    uint32_t magic;
    uint16_t size;        /* 字号：每 em 的逻辑像素 */
    uint16_t line;        /* 行高：'\n' 往下走这么多 */
    uint16_t baseline;    /* 基线到行顶的距离 */
    uint16_t glyphs;
    int32_t  missing;     /* 没有的字符往右走的宽度（16.16） */
    uint32_t bitmap;      /* 1 倍的字形表的偏移 */
    uint32_t outline;     /* 轮廓表的偏移，0 表示没有（经典档、没做高清的游戏、机型专属的字体） */
    uint16_t upem;        /* 字体单位：每 em 多少个（有轮廓时不为 0） */
    uint16_t reserved0;
    uint32_t reserved1;
} gwa_tfont;

typedef struct gwa_tfont_char {
    uint32_t code;        /* Unicode 码位 */
    int32_t  advance;     /* 前进宽度（16.16），各密度相同 */
} gwa_tfont_char;

/* 一个字形在某个密度下的位图：h 行、每行 w 个字节，每个字节是覆盖率（0 没有，255 全覆盖）。
 * 位图左上角相对笔的位置（x）和行顶（y）的偏移是这个密度下的物理像素。 */
typedef struct gwa_tfont_glyph {
    uint32_t offset;      /* 位图从这一块开头算起的偏移 */
    uint16_t w, h;
    int16_t  x, y;
} gwa_tfont_glyph;

/* 一个字形的轮廓：points 个 gwa_tfont_point，从轮廓那一块开头算起的偏移是 offset。没有轮廓的字形（空格）points 是 0。 */
typedef struct gwa_tfont_outline {
    uint32_t offset;
    uint16_t points;
    uint16_t reserved;
} gwa_tfont_outline;

/* 轮廓上的点：字体单位的 2 倍（隐含的曲线上的点已经插进去，坐标可能是奇数），y 向上。flags 的第 0 位表示在曲线上
 * （否则是二次曲线的控制点，前后都是曲线上的点），第 1 位表示开始一条新的闭合轮廓（每条轮廓的最后一个点和第一个相同）。 */
#define GWA_TFONT_ON    1u
#define GWA_TFONT_START 2u
typedef struct gwa_tfont_point {
    int16_t  x, y;
    uint16_t flags;
} gwa_tfont_point;

/* 调色板：文件头之后是 count 个 gw_color（0xRRGGBB），对应索引 first..first+count-1。 */
#define GWA_PALETTE_MAGIC 0x4C505747u /* "GWPL" */
typedef struct gwa_palette {
    uint32_t magic;
    uint16_t first;
    uint16_t count;
} gwa_palette;

/* 声音：单声道 16 位 22050Hz，用 IMA ADPCM 编码。文件头之后是若干个 block_size 字节的块，
 * 每块以 gwa_sound_block 开头，后面每个字节存两个采样（先低 4 位，后高 4 位）。
 * 每块独立解码（预测值和步长索引从块头开始），所以可以按块流式读取和循环。
 * 最后一块可能不满：只存剩下的采样，长度是 4 + ceil(剩余采样数 / 2) 字节。 */
#define GWA_SOUND_MAGIC      0x4E535747u /* "GWSN" */
#define GWA_SOUND_RATE       22050u
#define GWA_SOUND_BLOCK      256u        /* gw pack 生成的块大小，也是允许的最大值 */
#define GWA_SOUND_SFX        1u          /* 音效：常驻内存 */
#define GWA_SOUND_MUSIC      2u          /* 音乐：从游戏包流式读取 */
typedef struct gwa_sound {
    uint32_t magic;
    uint32_t sample_count;
    uint16_t sample_rate;  /* GWA_SOUND_RATE */
    uint16_t block_size;   /* 每块字节数，偶数，8..GWA_SOUND_BLOCK */
    uint16_t kind;         /* GWA_SOUND_SFX 或 GWA_SOUND_MUSIC */
    uint16_t loop_block;   /* 循环播放时播完后回到第几块（前奏之后）；0 是从头循环 */
} gwa_sound;

typedef struct gwa_sound_block {
    int16_t predictor;     /* 解码本块第一个采样之前的预测值 */
    uint8_t step_index;    /* 0..88 */
    uint8_t reserved;
} gwa_sound_block;

/* 每块的采样数。 */
#define GWA_SOUND_BLOCK_SAMPLES(block_size) (((block_size) - 4u) * 2u)

GW_STATIC_ASSERT(sizeof(gwa_dir) == 8, "gwa_dir layout");
GW_STATIC_ASSERT(sizeof(gwa_entry) == 36, "gwa_entry layout");
GW_STATIC_ASSERT(sizeof(gwa_image) == 12, "gwa_image layout");
GW_STATIC_ASSERT(sizeof(gwa_image_variant) == 12, "gwa_image_variant layout");
GW_STATIC_ASSERT(sizeof(gwa_sound) == 16, "gwa_sound layout");
GW_STATIC_ASSERT(sizeof(gwa_sound_block) == 4, "gwa_sound_block layout");
GW_STATIC_ASSERT(sizeof(gwa_palette) == 8, "gwa_palette layout");
GW_STATIC_ASSERT(sizeof(gwa_map) == 12, "gwa_map layout");
GW_STATIC_ASSERT(sizeof(gwa_map_object) == 6, "gwa_map_object layout");
GW_STATIC_ASSERT(sizeof(gwa_font) == 12, "gwa_font layout");
GW_STATIC_ASSERT(sizeof(gwa_font_glyph) == 12, "gwa_font_glyph layout");
GW_STATIC_ASSERT(sizeof(gwa_tfont) == 32, "gwa_tfont layout");
GW_STATIC_ASSERT(sizeof(gwa_tfont_char) == 8, "gwa_tfont_char layout");
GW_STATIC_ASSERT(sizeof(gwa_tfont_glyph) == 12, "gwa_tfont_glyph layout");
GW_STATIC_ASSERT(sizeof(gwa_tfont_outline) == 8, "gwa_tfont_outline layout");
GW_STATIC_ASSERT(sizeof(gwa_tfont_point) == 6, "gwa_tfont_point layout");

GW_EXTERN_C_END

#endif
