/* Binary formats of the assets in a game package. The magic in each asset header tells the types apart; from now on
 * types are only appended, or extended in reserved fields. Written by gw pack; the Host Runtime and the firmware
 * parse them with sdk/src/core.
 * All integers are little-endian; every asset starts at a 4-byte aligned position. Games normally do not need to read
 * these structures directly. */
#ifndef GW_GWA_H
#define GW_GWA_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

/* Asset directory: the asset section of a game package (and the asset file read by the Host Runtime) starts with
 * it, followed directly by count entries sorted by the byte order of their names. offset counts from the start of the
 * asset section; every asset is aligned to 4 bytes. */
#define GWA_DIR_MAGIC  0x53415747u /* "GWAS" */
#define GWA_NAME_LEN   24u         /* Asset name, padded with NUL, at most 23 bytes */
#define GWA_TYPE_IMAGE   1u
#define GWA_TYPE_PALETTE 2u
#define GWA_TYPE_SOUND   3u
#define GWA_TYPE_DATA    4u        /* A data file copied as is; games read it with assets->read */
#define GWA_TYPE_MAP     5u        /* A tile map compiled from a text map; games read it with assets->read
                                    * (gw_map_load in the SDK's Kit) */
#define GWA_TYPE_FONT    6u        /* A proportional Unicode bitmap font, used as font of draw_text */
#define GWA_TYPE_TFONT   7u        /* Smooth text: glyphs with 8-bit coverage drawn from TrueType outlines (see
                                    * gwa_tfont), used as font of draw_text and draw_text_ex */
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

/* Indexed image (sprites, tile sets, fonts): the header is followed by the pixels frame by frame, height rows of
 * width bytes for each of the frames; every byte is a palette index, 0 is transparent.
 * When it is used as a font (font of draw_text), frame i is the glyph of character first_char + i; a first_char of 0
 * means starting at space (32). */
#define GWA_IMAGE_MAGIC 0x4D495747u /* "GWIM" */
/* Indexed image with its own palette (PNG assets are compiled to this): the header is followed by uint8_t colors
 * (1-255), uint8_t bytes per color, two reserved bytes, the colors themselves (for the indices 1..colors), and then
 * the pixels. The colors are in the native format of the profile of the game package (the renderer uses them
 * directly): 2 bytes each on the classic profile (RGB565), 4 bytes each on the modern profile (0x00RRGGBB). The image
 * is drawn with its own colors and not with the system palette, so set_palette has no effect on it; pixels with an
 * index greater than colors are not drawn. */
#define GWA_IMAGE_PAL_MAGIC 0x50495747u /* "GWIP" */
typedef struct gwa_image {
    uint32_t magic;
    uint16_t width;
    uint16_t height;
    uint16_t frames;
    uint16_t first_char;
} gwa_image;

/* HD image (ABI 2.2; PNG assets named NAME@2x.png become this, see docs/sdk-and-abi.md on drawing HD at the screen scale). In the
 * header, width and height are the logical size of one frame and first_char is 0. Then come uint8_t count (1-8), three
 * reserved bytes and count gwa_image_variant entries (densities from 1, ascending), then the pixels of each variant: density d
 * has frames frames of (width * d) x (height * d) pixels, 0xAARRGGBB with straight alpha (fully transparent ones are 0),
 * stored as encoding says (ABI 2.17; 0 in older packages). An unknown encoding means a damaged asset.
 * The system reads only the 1x variant and the one for its density, and picks one by the scale of the target (gw_api.h, screen
 * modes). Only in the asset section of the modern tier. */
#define GWA_IMAGE_RGBA_MAGIC 0x41495747u /* "GWIA" */
typedef struct gwa_image_variant {
    uint8_t  density;
    uint8_t  encoding; /* GWA_ENCODING_* */
    uint8_t  reserved[2];
    uint32_t offset; /* from the first byte of the asset */
    uint32_t size;   /* bytes as stored */
} gwa_image_variant;
#define GWA_ENCODING_RAW     0u /* as is */
/* Compressed pixels. The frames are stacked into one picture of height * d * frames rows. First one filter byte per row (as in
 * PNG: 0 none, 1 left, 2 up, 3 average, 4 Paeth; left means 4 bytes back), then a raw deflate stream (RFC 1951) that unpacks to
 * exactly the bytes of all pixels. Green is subtracted from blue and red in each pixel before filtering; a row stores all its
 * blue bytes first, then green, red and alpha. */
#define GWA_ENCODING_DEFLATE 1u

/* Tile map: the header is followed by width x height 16-bit cells (stored row by row, with the values of GW_TILE_* in
 * gw_api.h), then by the objects (the characters marked as object in the text map: the start, coins, enemies and so
 * on; the cells they are in are empty), in row order. */
#define GWA_MAP_MAGIC 0x504D5747u /* "GWMP" */
typedef struct gwa_map {
    uint32_t magic;
    uint16_t width;
    uint16_t height;
    uint16_t objects;
    uint16_t reserved;
} gwa_map;

typedef struct gwa_map_object {
    uint8_t  kind;     /* The character in the text map */
    uint8_t  reserved;
    uint16_t col, row;
} gwa_map_object;

/* Bitmap font: the header is followed by glyphs gwa_font_glyph entries (in ascending order of code point), then by
 * the bitmap area.
 * The bitmap of each glyph has height rows of (width + 7) / 8 bytes, high bit on the left, 1 is ink. The top left
 * corner of the bitmap is the position of the pen, which moves right by advance pixels after drawing. A character
 * that is not in the font is drawn as a hollow box (missing - 1 wide) and moves the pen right by missing. */
#define GWA_FONT_MAGIC 0x4E465747u /* "GWFN" */
typedef struct gwa_font {
    uint32_t magic;
    uint16_t height;   /* Line height: the height of the bitmaps; '\n' moves down by this much */
    uint16_t glyphs;
    uint16_t missing;  /* How far a character that is not in the font moves the pen right */
    uint16_t reserved;
} gwa_font;

typedef struct gwa_font_glyph {
    uint32_t code;     /* Unicode code point */
    uint32_t offset;   /* Position of the bitmap in the bitmap area */
    uint8_t  width;    /* Width of the bitmap */
    uint8_t  advance;
    uint16_t reserved;
} gwa_font_glyph;

/* Smooth text (ABI 2.3; stores outlines since ABI 2.6): gw pack draws the TrueType glyphs at the font size as 1x
 * glyphs with 8-bit coverage (tools/assets/aafont.go). Games for the modern profile that have an hd version also store
 * the outlines of the glyphs, and in hd mode the system draws the glyphs at the exact scale of this device
 * (gwr_tfont_raster in gw_render.c, the same algorithm as aafont.go; at a whole-number scale the glyphs are
 * byte-identical to those drawn by gw pack; docs/sdk-and-abi.md).
 * The header is followed by glyphs gwa_tfont_char entries (in ascending order of code point). bitmap is the offset of
 * the 1x block from the start of the file: glyphs gwa_tfont_glyph entries (one for each entry of the character table),
 * followed by the bitmaps, up to outline (or to the end of the file if there are no outlines), aligned to 4 bytes.
 * If outline is not 0, it is the offset of the outline block: glyphs gwa_tfont_outline entries, followed by the points
 * of the glyphs (gwa_tfont_point), up to the end of the file.
 * The system first reads only the header and the character table (to measure widths), and reads the other blocks when
 * the 1x glyphs or the outlines are needed.
 * Font size, line height, baseline and advance widths are in logical pixels; the bitmaps and offsets of the 1x glyphs
 * are in physical pixels (which at 1x are also logical pixels). */
#define GWA_TFONT_MAGIC 0x32545747u /* "GWT2" (since ABI 2.6; "GWTF" of ABI 2.3-2.5 is the old format with glyphs
                                     * already drawn at each density, and is treated as invalid) */
typedef struct gwa_tfont {
    uint32_t magic;
    uint16_t size;        /* Font size: logical pixels per em */
    uint16_t line;        /* Line height: '\n' moves down by this much */
    uint16_t baseline;    /* Distance from the top of the line to the baseline */
    uint16_t glyphs;
    int32_t  missing;     /* How far a character that is not in the font moves the pen right (16.16) */
    uint32_t bitmap;      /* Offset of the 1x glyph table */
    uint32_t outline;     /* Offset of the outline table, 0 if there is none (classic profile, games
                           * without an hd version) */
    uint16_t upem;        /* Font units: how many per em (not 0 if there are outlines) */
    uint16_t reserved0;
    uint32_t reserved1;
} gwa_tfont;

typedef struct gwa_tfont_char {
    uint32_t code;        /* Unicode code point */
    int32_t  advance;     /* Advance width (16.16), the same at every density */
} gwa_tfont_char;

/* Bitmap of one glyph at one density: h rows of w bytes, each byte is the coverage (0 none, 255 full).
 * The offsets of the top left corner of the bitmap from the pen (x) and from the top of the line (y) are in physical
 * pixels at this density. */
typedef struct gwa_tfont_glyph {
    uint32_t offset;      /* Offset of the bitmap from the start of this block */
    uint16_t w, h;
    int16_t  x, y;
} gwa_tfont_glyph;

/* Outline of one glyph: points gwa_tfont_point entries, at offset from the start of the outline block. For a glyph
 * without an outline (space) points is 0. */
typedef struct gwa_tfont_outline {
    uint32_t offset;
    uint16_t points;
    uint16_t reserved;
} gwa_tfont_outline;

/* A point on an outline: in units of 1/2 font unit (the implied on-curve points have already been inserted, so
 * coordinates can be odd), y pointing up. Bit 0 of flags means the point is on the curve (otherwise it is the control
 * point of a quadratic curve, with on-curve points before and after it); bit 1 means it starts a new closed contour
 * (the last point of each contour is the same as the first). */
#define GWA_TFONT_ON    1u
#define GWA_TFONT_START 2u
typedef struct gwa_tfont_point {
    int16_t  x, y;
    uint16_t flags;
} gwa_tfont_point;

/* Palette: the header is followed by count gw_color values (0xRRGGBB) for the indices first..first+count-1. */
#define GWA_PALETTE_MAGIC 0x4C505747u /* "GWPL" */
typedef struct gwa_palette {
    uint32_t magic;
    uint16_t first;
    uint16_t count;
} gwa_palette;

/* Sound: mono, 16 bits, 22050 Hz, encoded as IMA ADPCM. The header is followed by blocks of block_size bytes.
 * Each block starts with a gwa_sound_block, and every byte after it holds two samples (first the low 4 bits,
 * then the high 4 bits).
 * Each block is decoded on its own (predictor and step index start from the block header), so sound can be
 * streamed and looped by blocks.
 * The last block may be incomplete: only the remaining samples are stored, and its length is 4 +
 * ceil(remaining samples / 2) bytes. */
#define GWA_SOUND_MAGIC      0x4E535747u /* "GWSN" */
#define GWA_SOUND_RATE       22050u
#define GWA_SOUND_BLOCK      256u        /* The block size gw pack writes, and the largest allowed */
#define GWA_SOUND_SFX        1u          /* Sound effect: stays in memory */
#define GWA_SOUND_MUSIC      2u          /* Music: streamed from the game package */
typedef struct gwa_sound {
    uint32_t magic;
    uint32_t sample_count;
    uint16_t sample_rate;  /* GWA_SOUND_RATE */
    uint16_t block_size;   /* Bytes per block, even, 8..GWA_SOUND_BLOCK */
    uint16_t kind;         /* GWA_SOUND_SFX or GWA_SOUND_MUSIC */
    uint16_t loop_block;   /* When looping, the block to go back to after the end (after the intro);
                            * 0 loops from the start */
} gwa_sound;

typedef struct gwa_sound_block {
    int16_t predictor;     /* Predictor before the first sample of this block is decoded */
    uint8_t step_index;    /* 0..88 */
    uint8_t reserved;
} gwa_sound_block;

/* Number of samples per block. */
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
