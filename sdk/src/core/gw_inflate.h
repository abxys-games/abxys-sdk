/* Unpacks the compressed pixels in assets (GWA_ENCODING_DEFLATE in gwa.h). Only HD images of the modern tier use it; it is not
 * built into the G&W firmware. */
#ifndef GW_INFLATE_H
#define GW_INFLATE_H

#include <stdint.h>

/* Reads len bytes of the compressed data from byte off; returns non-zero on success. */
typedef int (*gwz_read_fn)(void *ctx, uint32_t off, void *buf, uint32_t len);

/* Unpacks raw deflate (RFC 1951). The input is size bytes, fetched in blocks with read; the output must be exactly dst_size bytes
 * and nothing is written past it. Returns 1 on success and 0 for truncated data, trailing bytes, a length or distance out of
 * range or an invalid Huffman table.
 * dst itself is the window; apart from it only static tables and an input buffer are used, so this is not reentrant. */
int gwz_inflate(gwz_read_fn read, void *ctx, uint32_t size, uint8_t *dst, uint32_t dst_size);

/* Unpacks one variant of compressed HD pixels (format: GWA_ENCODING_DEFLATE in gwa.h): rows rows of width 4-byte pixels, written
 * to dst (width * rows * 4 bytes). width is at most GWZ_MAX_WIDTH. */
#define GWZ_MAX_WIDTH 4096u
int gwz_image(gwz_read_fn read, void *ctx, uint32_t size, uint8_t *dst, uint32_t width, uint32_t rows);

#endif
