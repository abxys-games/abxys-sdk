/* NEON kernels of the software renderer on aarch64, only included by gw_render.c. They only handle modern-profile
 * canvases (4 bytes per pixel, 0x00RRGGBB).
 * Each kernel computes the same integers as the scalar loop for the same step in gw_render.c, and the results are
 * identical bit for bit (tests/aarch64/check-render.sh compares the pictures of the two builds). Other CPUs use
 * the scalar loops, and those define the algorithm. Compiling with -DGWR_NO_SIMD uses the scalar loops everywhere.
 * A row kernel returns how many pixels it drew (a multiple of 4); the scalar loop of the caller draws the
 * remaining ones, fewer than 4. */
#ifndef GW_RENDER_NEON_H
#define GW_RENDER_NEON_H

#include <arm_neon.h>

#define NEON_RGB vdupq_n_u32(0xFFFFFFu)
#define U8(v) vreinterpretq_u8_u32(v)
#define U32(v) vreinterpretq_u32_u8(v)

/* The high bytes of every component of two 16-bit vectors, put together into 16 bytes: each shifted
 * right by 8, then combined. */
static ALWAYS_INLINE uint8x16_t neon_high8(uint16x8_t lo, uint16x8_t hi)
{
    return vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi));
}

/* Expands the weights (0..256) of 4 pixels to the 4 channels of each pixel. */
static ALWAYS_INLINE uint16x8x2_t neon_weights(uint16x4_t w)
{
    uint32x2_t a = vreinterpret_u32_u16(vzip1_u16(w, w)), b = vreinterpret_u32_u16(vzip2_u16(w, w));
    uint16x8x2_t r;
    r.val[0] = vreinterpretq_u16_u32(vcombine_u32(vzip1_u32(a, a), vzip2_u32(a, a)));
    r.val[1] = vreinterpretq_u16_u32(vcombine_u32(vzip1_u32(b, b), vzip2_u32(b, b)));
    return r;
}

/* Per channel (s*w + d*(256 - w)) >> 8, computed as d*256 + (s - d)*w. Intermediate results are modulo 65536; the sum
 * is at most 65280, so the modulo does not change it. */
static ALWAYS_INLINE uint8x16_t neon_lerp(uint8x16_t d, uint8x16_t s, uint16x8x2_t w)
{
    uint8x16_t zero = vdupq_n_u8(0);
    uint16x8_t lo = vreinterpretq_u16_u8(vzip1q_u8(zero, d)), hi = vreinterpretq_u16_u8(vzip2q_u8(zero, d));
    lo = vmlaq_u16(lo, vsubl_u8(vget_low_u8(s), vget_low_u8(d)), w.val[0]);
    hi = vmlaq_u16(hi, vsubl_high_u8(s, d), w.val[1]);
    return neon_high8(lo, hi);
}

/* Blends 4 pixels with blend mode mode and per-channel weights w (the modern-profile part of blend_px). The top byte
 * is ignored; the caller clears it before writing. */
static ALWAYS_INLINE uint8x16_t neon_blend(uint32_t mode, uint8x16_t d, uint8x16_t s, uint16x8x2_t w)
{
    if (mode == GW_BLEND_NONE) {
        return s;
    }
    if (mode == GW_BLEND_ADD) {
        return vqaddq_u8(d, neon_high8(vmulq_u16(vmovl_u8(vget_low_u8(s)), w.val[0]), vmulq_u16(vmovl_high_u8(s), w.val[1])));
    }
    if (mode == GW_BLEND_MULTIPLY) { /* d*(s + 1) = d*s + d */
        s = neon_high8(vaddw_u8(vmull_u8(vget_low_u8(d), vget_low_u8(s)), vget_low_u8(d)), vaddw_high_u8(vmull_high_u8(d, s), d));
    }
    return neon_lerp(d, s, w);
}

/* Draws 4 pixels onto d by their own coverage cov (0..256) (the modern-profile part of blend_cov); pixels with cov 0
 * are left alone. a is the weight of the opacity. */
static ALWAYS_INLINE uint32x4_t neon_cover(uint32_t mode, uint32_t a, uint32x4_t cov, uint32x4_t d, uint32x4_t s)
{
    uint32x4_t w = mode == GW_BLEND_NONE ? cov : vshrq_n_u32(vmulq_n_u32(cov, a), 8);
    uint8x16_t v = neon_blend(mode == GW_BLEND_NONE ? GW_BLEND_ALPHA : mode, U8(d), U8(s), neon_weights(vmovn_u32(w)));
    return vbslq_u32(vceqzq_u32(cov), d, vandq_u32(U32(v), NEON_RGB));
}

/* Expands once per blend mode, so the mode is a constant inside the loop. */
#define NEON_MODES(CALL)                                                                                               \
    switch (mode) {                                                                                                    \
    case GW_BLEND_ALPHA: return CALL(GW_BLEND_ALPHA);                                                                  \
    case GW_BLEND_ADD: return CALL(GW_BLEND_ADD);                                                                      \
    case GW_BLEND_MULTIPLY: return CALL(GW_BLEND_MULTIPLY);                                                            \
    default: return CALL(GW_BLEND_NONE);                                                                               \
    }

/* Fills a run with one color v (row_fill). */
static ALWAYS_INLINE int64_t neon_fill_in(uint32_t *d, int64_t n, uint32_t v, uint32_t mode, uint32_t a)
{
    uint8x16_t s = U8(vdupq_n_u32(v));
    int64_t k = 0;
    if (mode == GW_BLEND_NONE) {
        for (; k + 8 <= n; k += 8) {
            vst1q_u32(d + k, U32(s));
            vst1q_u32(d + k + 4, U32(s));
        }
        for (; k + 4 <= n; k += 4) {
            vst1q_u32(d + k, U32(s));
        }
        return k;
    }
    uint16x8_t wa = vdupq_n_u16((uint16_t)a);
    uint16x8x2_t w = {{wa, wa}};
    uint16x8_t sa = vmulq_u16(vmovl_u8(vget_low_u8(s)), wa); /* source times weight: the same for the whole run, so
                                                              * compute it first (all 4 pixels are the same) */
    uint8x16_t add = neon_high8(sa, sa);
    uint16x8_t na = vsubq_u16(vdupq_n_u16(256), wa);
    for (; k + 4 <= n; k += 4) {
        uint8x16_t p = U8(vld1q_u32(d + k)), r;
        if (mode == GW_BLEND_ALPHA) {
            r = neon_high8(vmlaq_u16(sa, vmovl_u8(vget_low_u8(p)), na), vmlaq_u16(sa, vmovl_high_u8(p), na));
        } else if (mode == GW_BLEND_ADD) {
            r = vqaddq_u8(p, add);
        } else {
            r = neon_blend(mode, p, s, w);
        }
        vst1q_u32(d + k, vandq_u32(U32(r), NEON_RGB));
    }
    return k;
}
static int64_t neon_fill(uint32_t *d, int64_t n, uint32_t v, uint32_t mode, uint32_t a)
{
#define CALL(M) neon_fill_in(d, n, v, M, a)
    NEON_MODES(CALL)
#undef CALL
}

/* Draws a run of 0x??RRGGBB source pixels (the top byte is ignored) with one weight; when keyed,
 * GW_COLOR_KEY is transparent. */
static ALWAYS_INLINE int64_t neon_copy_in(uint32_t *d, const uint32_t *s, int64_t n, int keyed, uint32_t mode, uint32_t a)
{
    uint16x8_t wa = vdupq_n_u16((uint16_t)a);
    uint16x8x2_t w = {{wa, wa}};
    int64_t k = 0;
    for (; k + 4 <= n; k += 4) {
        uint32x4_t v = vandq_u32(vld1q_u32(s + k), NEON_RGB), p = vdupq_n_u32(0);
        if (keyed || mode != GW_BLEND_NONE) {
            p = vld1q_u32(d + k);
        }
        uint32x4_t r = mode == GW_BLEND_NONE ? v : vandq_u32(U32(neon_blend(mode, U8(p), U8(v), w)), NEON_RGB);
        if (keyed) {
            r = vbslq_u32(vceqq_u32(v, vdupq_n_u32(GW_COLOR_KEY)), p, r);
        }
        vst1q_u32(d + k, r);
    }
    return k;
}
static int64_t neon_copy(uint32_t *d, const uint32_t *s, int64_t n, int keyed, uint32_t mode, uint32_t a)
{
#define CALL(M) (keyed ? neon_copy_in(d, s, n, 1, M, a) : neon_copy_in(d, s, n, 0, M, a))
    NEON_MODES(CALL)
#undef CALL
}

/* A run of true-color (0xAARRGGBB) source pixels: fully transparent ones are skipped; without blending, fully opaque
 * ones are written directly. */
static ALWAYS_INLINE int64_t neon_rgba_in(uint32_t *d, const uint32_t *s, int64_t n, uint32_t mode, uint32_t a)
{
    int64_t k = 0;
    for (; k + 4 <= n; k += 4) {
        uint32x4_t v = vld1q_u32(s + k), al = vshrq_n_u32(v, 24);
        uint32_t most = vmaxvq_u32(al);
        if (most == 0) {
            continue;
        }
        if (mode == GW_BLEND_NONE && most == 255u && vminvq_u32(al) == 255u) {
            vst1q_u32(d + k, vandq_u32(v, NEON_RGB));
            continue;
        }
        vst1q_u32(d + k, neon_cover(mode, a, vsraq_n_u32(al, al, 7), vld1q_u32(d + k), v));
    }
    return k;
}
static int64_t neon_rgba(uint32_t *d, const uint32_t *s, int64_t n, uint32_t mode, uint32_t a)
{
#define CALL(M) neon_rgba_in(d, s, n, M, a)
    NEON_MODES(CALL)
#undef CALL
}

/* One row of smooth text: color v; the coverage of each pixel is one byte of cov (0..255). */
static ALWAYS_INLINE int64_t neon_glyph_in(uint32_t *d, const uint8_t *cov, int64_t n, uint32_t v, uint32_t mode, uint32_t a)
{
    uint32x4_t s = vdupq_n_u32(v);
    int64_t k = 0;
    for (; k + 4 <= n; k += 4) {
        uint32_t four;
        memcpy(&four, cov + k, 4);
        if (four == 0) {
            continue;
        }
        if (four == 0xFFFFFFFFu && mode == GW_BLEND_NONE) {
            vst1q_u32(d + k, s);
            continue;
        }
        uint32x4_t c = vmovl_u16(vget_low_u16(vmovl_u8(vcreate_u8(four))));
        vst1q_u32(d + k, neon_cover(mode, a, vsraq_n_u32(c, c, 7), vld1q_u32(d + k), s));
    }
    return k;
}
static int64_t neon_glyph(uint32_t *d, const uint8_t *cov, int64_t n, uint32_t v, uint32_t mode, uint32_t a)
{
#define CALL(M) neon_glyph_in(d, cov, n, v, M, a)
    NEON_MODES(CALL)
#undef CALL
}

/* Colors v and coverage cov (0..256) that repeat every 4 pixels: the fully covered part of a shape
 * with a vertical gradient. */
static ALWAYS_INLINE int64_t neon_run4_in(uint32_t *d, int64_t n, uint32x4_t v, uint32x4_t cov, uint32_t mode, uint32_t a)
{
    int64_t k = 0;
    if (mode == GW_BLEND_NONE && vminvq_u32(cov) == 256u) {
        for (; k + 4 <= n; k += 4) {
            vst1q_u32(d + k, v);
        }
        return k;
    }
    for (; k + 4 <= n; k += 4) {
        vst1q_u32(d + k, neon_cover(mode, a, cov, vld1q_u32(d + k), v));
    }
    return k;
}
static int64_t neon_run4(uint32_t *d, int64_t n, const uint32_t v[4], const uint32_t cov[4], uint32_t mode, uint32_t a)
{
    uint32x4_t vv = vld1q_u32(v), vc = vld1q_u32(cov);
#define CALL(M) neon_run4_in(d, n, vv, vc, M, a)
    NEON_MODES(CALL)
#undef CALL
}

/* floor(sqrt(v)) for v below 4e9. After two iterations the single-precision estimate has an error far below 1, so the
 * truncated value is off by at most 1; integers then check and correct it. */
static ALWAYS_INLINE uint32x4_t neon_isqrt(uint32x4_t v)
{
    float32x4_t x = vcvtq_f32_u32(v), e = vrsqrteq_f32(x);
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    uint32x4_t r = vcvtq_u32_f32(vmulq_f32(x, e)); /* when v is 0, 0 * infinity is NaN, which converts to 0 */
    r = vaddq_u32(r, vcgtq_u32(vmulq_u32(r, r), v));
    return vsubq_u32(r, vcgtq_u32(vmlsq_u32(v, r, r), vaddq_u32(r, r)));
}

/* Bilinear sampling of 4 pixels, each with its 2x2 source pixels inside the block: p[k] points to the top-left one,
 * and down is the distance to the next row.
 * t holds the top-left, top-right, bottom-left and bottom-right pixels of the 4 samples, in this order. */
static ALWAYS_INLINE void neon_taps(const uint32_t *const p[4], int64_t down, uint32x4_t t[4])
{
    uint32x4_t t01 = vcombine_u32(vld1_u32(p[0]), vld1_u32(p[1])), t23 = vcombine_u32(vld1_u32(p[2]), vld1_u32(p[3]));
    uint32x4_t b01 = vcombine_u32(vld1_u32(p[0] + down), vld1_u32(p[1] + down));
    uint32x4_t b23 = vcombine_u32(vld1_u32(p[2] + down), vld1_u32(p[3] + down));
    t[0] = vuzp1q_u32(t01, t23);
    t[1] = vuzp2q_u32(t01, t23);
    t[2] = vuzp1q_u32(b01, b23);
    t[3] = vuzp2q_u32(b01, b23);
}

/* The color when all sample points are opaque. fu and fv are the weights (0..256) of the right column and the bottom
 * row. As in hd_rows, the color is the sum of the four times their weights (which add up to 65536), shifted right by
 * 16: first combined horizontally (at most 65280, fits in 16 bits), then vertically, with no rounding in between. */
static ALWAYS_INLINE uint32x4_t neon_bilinear(const uint32x4_t t[4], uint32x4_t fu, uint32x4_t fv)
{
    uint8x16_t t0 = U8(t[0]), t1 = U8(t[1]), b0 = U8(t[2]), b1 = U8(t[3]);
    uint8x16_t zero = vdupq_n_u8(0);
    uint16x8x2_t wu = neon_weights(vmovn_u32(fu)), wv = neon_weights(vmovn_u32(fv));
    uint16x8_t top[2], bottom[2], out[2];
    top[0] = vmlaq_u16(vreinterpretq_u16_u8(vzip1q_u8(zero, t0)), vsubl_u8(vget_low_u8(t1), vget_low_u8(t0)), wu.val[0]);
    top[1] = vmlaq_u16(vreinterpretq_u16_u8(vzip2q_u8(zero, t0)), vsubl_high_u8(t1, t0), wu.val[1]);
    bottom[0] = vmlaq_u16(vreinterpretq_u16_u8(vzip1q_u8(zero, b0)), vsubl_u8(vget_low_u8(b1), vget_low_u8(b0)), wu.val[0]);
    bottom[1] = vmlaq_u16(vreinterpretq_u16_u8(vzip2q_u8(zero, b0)), vsubl_high_u8(b1, b0), wu.val[1]);
    for (int i = 0; i < 2; i++) {
        uint16x8_t f = wv.val[i], nf = vsubq_u16(vdupq_n_u16(256), f);
        uint32x4_t lo = vmlal_u16(vmull_u16(vget_low_u16(top[i]), vget_low_u16(nf)), vget_low_u16(bottom[i]), vget_low_u16(f));
        uint32x4_t hi = vmlal_high_u16(vmull_high_u16(top[i], nf), bottom[i], f);
        out[i] = vuzp2q_u16(vreinterpretq_u16_u32(lo), vreinterpretq_u16_u32(hi));
    }
    return vandq_u32(U32(vuzp1q_u8(vreinterpretq_u8_u16(out[0]), vreinterpretq_u8_u16(out[1]))), NEON_RGB);
}

/* The color of true-color sample points weighted by opacity. *cov is the coverage (0..256), 0 when none of them is
 * visible. A truncated single-precision division gives the same result as integer division: the numerator is below
 * 2^24 and the quotient below 256; when the quotient is not an integer it is at least 1/65536 away from the integer
 * above, which single precision can just tell apart in this range. */
static ALWAYS_INLINE uint32x4_t neon_bilinear_alpha(const uint32x4_t t[4], uint32x4_t fu, uint32x4_t fv, uint32x4_t *cov)
{
    uint32x4_t one = vdupq_n_u32(256), byte = vdupq_n_u32(255), nu = vsubq_u32(one, fu), nv = vsubq_u32(one, fv);
    uint32x4_t w[4] = {vmulq_u32(nu, nv), vmulq_u32(fu, nv), vmulq_u32(nu, fv), vmulq_u32(fu, fv)};
    uint32x4_t sum = vdupq_n_u32(0), r = sum, g = sum, b = sum;
    for (int i = 0; i < 4; i++) {
        uint32x4_t a = vshrq_n_u32(t[i], 24);
        uint32x4_t wk = vshrq_n_u32(vmulq_u32(w[i], vsraq_n_u32(a, a, 7)), 8);
        sum = vaddq_u32(sum, wk);
        r = vmlaq_u32(r, vandq_u32(vshrq_n_u32(t[i], 16), byte), wk);
        g = vmlaq_u32(g, vandq_u32(vshrq_n_u32(t[i], 8), byte), wk);
        b = vmlaq_u32(b, vandq_u32(t[i], byte), wk);
    }
    float32x4_t d = vcvtq_f32_u32(sum); /* when it is 0, 0 / 0 is NaN, which converts to 0 */
    r = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(r), d));
    g = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(g), d));
    b = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(b), d));
    *cov = vrshrq_n_u32(sum, 8);
    return vsliq_n_u32(vsliq_n_u32(b, g, 8), r, 16);
}

/* A box blur of radius r on 4 lines side by side (the modern-profile part of box_lines). */
static ALWAYS_INLINE uint8x16_t neon_lanes_get(const uint32_t *p, int64_t lane)
{
    if (lane == 1) {
        return U8(vandq_u32(vld1q_u32(p), NEON_RGB));
    }
    uint32x4_t v = vld1q_dup_u32(p);
    v = vld1q_lane_u32(p + lane, v, 1);
    v = vld1q_lane_u32(p + 2 * lane, v, 2);
    v = vld1q_lane_u32(p + 3 * lane, v, 3);
    return U8(vandq_u32(v, NEON_RGB));
}
static ALWAYS_INLINE void neon_box(uint32_t *p, int64_t lane, int64_t step, int32_t n, int32_t r)
{
    uint8x16_t ring[65], first = neon_lanes_get(p, lane), last = neon_lanes_get(p + (n - 1) * step, lane);
    uint16x4_t inv = vdup_n_u16((uint16_t)(65536u / (uint32_t)(2 * r + 1)));
    uint16x8_t s0 = vdupq_n_u16(0), s1 = s0; /* the sum of each channel is at most 129 * 255, which fits in 16 bits */
    for (int32_t k = -r; k <= r; k++) {
        uint8x16_t v = k < 0 ? first : k >= n ? last : neon_lanes_get(p + k * step, lane);
        s0 = vaddw_u8(s0, vget_low_u8(v));
        s1 = vaddw_high_u8(s1, v);
    }
    int32_t wpos = 0;
    for (int32_t x = 0; x < n; x++, p += step) {
        int32_t rpos = wpos == r ? 0 : wpos + 1;
        ring[wpos] = neon_lanes_get(p, lane);
        uint16x8_t h0 = vuzp2q_u16(vreinterpretq_u16_u32(vmull_u16(vget_low_u16(s0), inv)), vreinterpretq_u16_u32(vmull_u16(vget_high_u16(s0), inv)));
        uint16x8_t h1 = vuzp2q_u16(vreinterpretq_u16_u32(vmull_u16(vget_low_u16(s1), inv)), vreinterpretq_u16_u32(vmull_u16(vget_high_u16(s1), inv)));
        uint32x4_t out = U32(vuzp1q_u8(vreinterpretq_u8_u16(h0), vreinterpretq_u8_u16(h1)));
        uint8x16_t vin = x + r + 1 >= n ? last : neon_lanes_get(p + (r + 1) * step, lane), vout = x < r ? first : ring[rpos];
        if (lane == 1) {
            vst1q_u32(p, out);
        } else {
            vst1q_lane_u32(p, out, 0);
            vst1q_lane_u32(p + lane, out, 1);
            vst1q_lane_u32(p + 2 * lane, out, 2);
            vst1q_lane_u32(p + 3 * lane, out, 3);
        }
        s0 = vsubw_u8(vaddw_u8(s0, vget_low_u8(vin)), vget_low_u8(vout));
        s1 = vsubw_high_u8(vaddw_high_u8(s1, vin), vout);
        wpos = rpos;
    }
}

#endif
