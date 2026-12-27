/* Pixel avatars (gw_avatar in gw.h): identical, pixel by pixel, to the avatars on the ABXYS website.
 * The website compares r() < probability in floating point. Here the probability is an integer threshold multiplied
 * by 2^32 (rounded up), which gives the same result without floating point on the MCU. */
#include "gw/gw.h"

/* mulberry32: pseudo-random numbers that depend only on the seed, 32 bits per call. */
static uint32_t next(uint32_t *a)
{
    *a += 0x6D2B79F5u;
    uint32_t t = *a;
    t = (t ^ (t >> 15)) * (t | 1u);
    t ^= t + (t ^ (t >> 7)) * (t | 61u);
    return t ^ (t >> 14);
}

/* 0..n-1: the website's Math.floor(r() * n). */
static uint32_t below(uint32_t *a, uint32_t n) { return (uint32_t)(((uint64_t)next(a) * n) >> 32); }

void gw_avatar(uint32_t seed, uint8_t pix[64], gw_color colors[4])
{
    /* Probability of body in the left half (columns 0-3): higher toward the center; the first and last rows are
     * also multiplied by 0.45 */
    static const uint32_t odds[2][4] = {{579820585u, 869730878u, 1198295876u, 1642824991u},
                                        {1288490189u, 1932735284u, 2662879724u, 3650722202u}};
    static const gw_color bodies[12] = {0xFF6B6Bu, 0xFF9F43u, 0xFECA57u, 0x1DD1A1u, 0x48DBFBu, 0x54A0FFu,
                                        0xA29BFEu, 0xFF9FF3u, 0x00D2D3u, 0x10AC84u, 0xEE5253u, 0xC8D6E5u};
    static const gw_color shades[12] = {0xAD4949u, 0xAD6C2Eu, 0xAD893Bu, 0x148E6Du, 0x3195ABu, 0x396DADu,
                                        0x6E69ADu, 0xAD6CA5u, 0x008F8Fu, 0x0B755Au, 0xA23838u, 0x88929Cu};
    static const gw_color backs[8] = {0x2B2D42u, 0x22313Fu, 0x3D2C3Eu, 0x1E3A34u, 0x3B3420u, 0x202A44u, 0x352F44u, 0x1F3B4Du};
    uint8_t half[8][4] = {{0}};
    uint32_t a = seed;
    for (uint32_t y = 0; y < 8u; y++) {
        for (uint32_t x = 0; x < 4u; x++) {
            half[y][x] = next(&a) < odds[y == 0 || y == 7u ? 0 : 1][x];
        }
    }
    for (uint32_t y = 2; y <= 5u; y++) { /* the center of the body is always filled, so there is room for the eyes */
        half[y][2] = half[y][3] = 1;
    }
    uint32_t ey = 2u + below(&a, 2), ex = 1u + below(&a, 2);
    for (uint32_t y = ey - 1u; y <= ey + 1u; y++) {
        for (uint32_t x = ex - 1u; x <= ex + 1u; x++) {
            half[y][x] = 1;
        }
    }
    half[ey][ex] = 3;
    for (uint32_t y = 6; y < 8u; y++) { /* in the bottom two rows the body is in the darker shade (the feet) */
        for (uint32_t x = 0; x < 4u; x++) {
            half[y][x] = half[y][x] == 1 ? 2 : half[y][x];
        }
    }
    for (uint32_t y = 0; y < 8u; y++) {
        for (uint32_t x = 0; x < 4u; x++) {
            pix[y * 8u + x] = pix[y * 8u + 7u - x] = half[y][x];
        }
    }
    uint32_t b = seed ^ 0x9E3779B9u;
    uint32_t body = below(&b, 12);
    colors[0] = backs[below(&b, 8)];
    colors[1] = bodies[body];
    colors[2] = shades[body];
    colors[3] = 0x16161Du;
}
