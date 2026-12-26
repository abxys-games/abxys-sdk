/* 软件渲染器在 aarch64 上的 NEON 内核，只由 gw_render.c 包含。都只处理现代档的画布（每像素 4 字节的 0x00RRGGBB）。
 * 每个内核和 gw_render.c 里同一段的标量循环算的是同样的整数，结果逐位相同（tests/aarch64/check-render.sh 比对两种编译的画面）；
 * 别的 CPU 上用标量循环，算法以标量的为准。编译时加 -DGWR_NO_SIMD 就都用标量的。
 * 行内核返回画了多少个像素（4 的倍数），剩下不足 4 个的由调用处的标量循环接着画。 */
#ifndef GW_RENDER_NEON_H
#define GW_RENDER_NEON_H

#include <arm_neon.h>

#define NEON_RGB vdupq_n_u32(0xFFFFFFu)
#define U8(v) vreinterpretq_u8_u32(v)
#define U32(v) vreinterpretq_u32_u8(v)

/* 两个 16 位向量每个分量的高字节，拼成 16 个字节：就是各自右移 8 位再合起来。 */
static ALWAYS_INLINE uint8x16_t neon_high8(uint16x8_t lo, uint16x8_t hi)
{
    return vuzp2q_u8(vreinterpretq_u8_u16(lo), vreinterpretq_u8_u16(hi));
}

/* 4 个像素各自的权重（0..256）展开到每个像素的 4 个通道上。 */
static ALWAYS_INLINE uint16x8x2_t neon_weights(uint16x4_t w)
{
    uint32x2_t a = vreinterpret_u32_u16(vzip1_u16(w, w)), b = vreinterpret_u32_u16(vzip2_u16(w, w));
    uint16x8x2_t r;
    r.val[0] = vreinterpretq_u16_u32(vcombine_u32(vzip1_u32(a, a), vzip2_u32(a, a)));
    r.val[1] = vreinterpretq_u16_u32(vcombine_u32(vzip1_u32(b, b), vzip2_u32(b, b)));
    return r;
}

/* 每个通道 (s·w + d·(256 − w)) >> 8，按 d·256 + (s − d)·w 算：中间结果按 65536 取模，和不超过 65280，取模以后不变。 */
static ALWAYS_INLINE uint8x16_t neon_lerp(uint8x16_t d, uint8x16_t s, uint16x8x2_t w)
{
    uint8x16_t zero = vdupq_n_u8(0);
    uint16x8_t lo = vreinterpretq_u16_u8(vzip1q_u8(zero, d)), hi = vreinterpretq_u16_u8(vzip2q_u8(zero, d));
    lo = vmlaq_u16(lo, vsubl_u8(vget_low_u8(s), vget_low_u8(d)), w.val[0]);
    hi = vmlaq_u16(hi, vsubl_high_u8(s, d), w.val[1]);
    return neon_high8(lo, hi);
}

/* 4 个像素按混合方式 mode、每个通道的权重 w 混合（blend_px 的现代档）。最高字节不管，写之前由调用处清掉。 */
static ALWAYS_INLINE uint8x16_t neon_blend(uint32_t mode, uint8x16_t d, uint8x16_t s, uint16x8x2_t w)
{
    if (mode == GW_BLEND_NONE) {
        return s;
    }
    if (mode == GW_BLEND_ADD) {
        return vqaddq_u8(d, neon_high8(vmulq_u16(vmovl_u8(vget_low_u8(s)), w.val[0]), vmulq_u16(vmovl_high_u8(s), w.val[1])));
    }
    if (mode == GW_BLEND_MULTIPLY) { /* d·(s + 1) = d·s + d */
        s = neon_high8(vaddw_u8(vmull_u8(vget_low_u8(d), vget_low_u8(s)), vget_low_u8(d)), vaddw_high_u8(vmull_high_u8(d, s), d));
    }
    return neon_lerp(d, s, w);
}

/* 4 个像素按各自的覆盖率 cov（0..256）画到 d 上（blend_cov 的现代档），cov 为 0 的不动。a 是不透明度的权重。 */
static ALWAYS_INLINE uint32x4_t neon_cover(uint32_t mode, uint32_t a, uint32x4_t cov, uint32x4_t d, uint32x4_t s)
{
    uint32x4_t w = mode == GW_BLEND_NONE ? cov : vshrq_n_u32(vmulq_n_u32(cov, a), 8);
    uint8x16_t v = neon_blend(mode == GW_BLEND_NONE ? GW_BLEND_ALPHA : mode, U8(d), U8(s), neon_weights(vmovn_u32(w)));
    return vbslq_u32(vceqzq_u32(cov), d, vandq_u32(U32(v), NEON_RGB));
}

/* 按混合方式展开一次：循环里混合方式是常量。 */
#define NEON_MODES(CALL)                                                                                               \
    switch (mode) {                                                                                                    \
    case GW_BLEND_ALPHA: return CALL(GW_BLEND_ALPHA);                                                                  \
    case GW_BLEND_ADD: return CALL(GW_BLEND_ADD);                                                                      \
    case GW_BLEND_MULTIPLY: return CALL(GW_BLEND_MULTIPLY);                                                            \
    default: return CALL(GW_BLEND_NONE);                                                                               \
    }

/* 一段写成同一个颜色 v（row_fill）。 */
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
    uint16x8_t sa = vmulq_u16(vmovl_u8(vget_low_u8(s)), wa); /* 源乘权重：整段不变，先算好（4 个像素都一样） */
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

/* 一段 0x??RRGGBB 的源像素（最高字节不管）按同一个权重画上去；keyed 时 GW_COLOR_KEY 透明。 */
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

/* 一段真彩色（0xAARRGGBB）的源像素：全透明的跳过，不混合时全不透明的直接写。 */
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

/* 平滑字的一行：颜色 v，每个像素的覆盖率是 cov 里的一个字节（0..255）。 */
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

/* 每 4 个像素重复一次的颜色 v 和覆盖率 cov（0..256）：竖直渐变的形状里全覆盖的一段。 */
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

/* floor(√v)，v 小于 4·10⁹。单精度的估计迭代两次后误差远小于 1，截断后最多差 1，再用整数核对、改正。 */
static ALWAYS_INLINE uint32x4_t neon_isqrt(uint32x4_t v)
{
    float32x4_t x = vcvtq_f32_u32(v), e = vrsqrteq_f32(x);
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    e = vmulq_f32(e, vrsqrtsq_f32(vmulq_f32(x, e), e));
    uint32x4_t r = vcvtq_u32_f32(vmulq_f32(x, e)); /* v 是 0 时 0 × ∞ 是 NaN，转成 0 */
    r = vaddq_u32(r, vcgtq_u32(vmulq_u32(r, r), v));
    return vsubq_u32(r, vcgtq_u32(vmlsq_u32(v, r, r), vaddq_u32(r, r)));
}

/* 双线性取样 4 个像素，每个的 2×2 源像素都在块内：p[k] 指向左上角那一个，down 是到下一行的距离。
 * t 依次是 4 个像素的左上、右上、左下、右下。 */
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

/* 取样点都不透明时的颜色。fu、fv 是右边一列、下边一行的权重（0..256）。和 hd_rows 一样，颜色是四个乘权重（和是 65536）
 * 再右移 16 位：先横着合（不超过 65280，放得进 16 位），再竖着合，中间不舍入。 */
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

/* 真彩色的取样点按不透明度加权的颜色，*cov 是覆盖率（0..256），一个都不可见的是 0。单精度的除法截断后和整数除法相同：
 * 分子不到 2²⁴，商不到 256、不是整数时离上面的整数至少 1/65536，单精度在这个范围里正好分得开。 */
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
    float32x4_t d = vcvtq_f32_u32(sum); /* 是 0 时 0 ÷ 0 是 NaN，转成 0 */
    r = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(r), d));
    g = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(g), d));
    b = vcvtq_u32_f32(vdivq_f32(vcvtq_f32_u32(b), d));
    *cov = vrshrq_n_u32(sum, 8);
    return vsliq_n_u32(vsliq_n_u32(b, g, 8), r, 16);
}

/* 并排 4 条线各做一次半径 r 的盒式模糊（box_lines 的现代档）。 */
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
    uint16x8_t s0 = vdupq_n_u16(0), s1 = s0; /* 每个通道的和不超过 129 × 255，放得进 16 位 */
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
