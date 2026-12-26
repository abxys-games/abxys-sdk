/* 确定性的数学工具：16.16 定点数、角度和三角函数、平方根、随机数。
 * 桌面和设备上的结果逐位相同，游戏应使用这些函数，不要用系统数学库（gw validate 会检查）。
 * 规则见 docs/sdk-and-abi.md 的“确定性”一节。 */
#ifndef GW_MATH_H
#define GW_MATH_H

#include "gw_api.h"

GW_EXTERN_C_BEGIN

/* ---- 16.16 定点数 ---- */

#define GW_FX_ONE  65536
#define GW_FX_HALF 32768
/* 编译期常量，例如 GW_FX(1.5)。只能用于常量，运行时请用 gw_fx_from_int。 */
#define GW_FX(x) ((gw_fixed)((x) * 65536.0))

static inline gw_fixed gw_fx_from_int(int32_t v) { return (gw_fixed)((uint32_t)v << 16); }
/* 向负无穷取整。 */
static inline int32_t gw_fx_floor(gw_fixed v) { return v >> 16; }
/* 四舍五入。 */
static inline int32_t gw_fx_round(gw_fixed v) { return (v + GW_FX_HALF) >> 16; }
static inline gw_fixed gw_fx_mul(gw_fixed a, gw_fixed b) { return (gw_fixed)(((int64_t)a * b) >> 16); }
/* b 为 0 时返回 0。 */
static inline gw_fixed gw_fx_div(gw_fixed a, gw_fixed b)
{
    return b == 0 ? 0 : (gw_fixed)(((int64_t)a * GW_FX_ONE) / b);
}
static inline gw_fixed gw_fx_abs(gw_fixed v) { return v < 0 ? -v : v; }

/* ---- 整数角度：一圈是 4096 个单位，0 指向 +x，逆时针（数学方向）增加 ---- */

#define GW_ANGLE_FULL    4096
#define GW_ANGLE_HALF    2048
#define GW_ANGLE_QUARTER 1024

/* 返回 16.16 定点数，误差小于 2^-14。角度可以是任意整数，按一圈取模。 */
gw_fixed gw_sin(int32_t angle);
gw_fixed gw_cos(int32_t angle);
/* 点 (x, y) 的方向角，结果在 0..4095；x、y 是同一单位的任意整数（也可以是定点数）。(0, 0) 返回 0。 */
int32_t gw_atan2(int32_t y, int32_t x);

/* ---- 平方根 ---- */

/* 向下取整的整数平方根。 */
uint32_t gw_isqrt(uint32_t v);
/* 定点数平方根；负数返回 0。 */
gw_fixed gw_fx_sqrt(gw_fixed v);

/* ---- 浮点版本（弧度）：只用基本运算实现，桌面和设备逐位相同 ---- */

#define GW_PI 3.14159265358979f

float gw_sinf(float x);
float gw_cosf(float x);
float gw_atan2f(float y, float x);
/* IEEE 754 的平方根本身是精确舍入的，两端结果相同。负数返回 0。 */
float gw_sqrtf(float x);

/* ---- 随机数：xoshiro128**，同一种子在所有平台上产生相同的序列 ---- */

typedef struct gw_rng {
    uint32_t s[4];
} gw_rng;

void gw_rng_seed(gw_rng *rng, uint32_t seed);
uint32_t gw_rng_next(gw_rng *rng);
/* 0..n-1 之间均匀分布的整数；n 为 0 时返回 0。 */
uint32_t gw_rng_below(gw_rng *rng, uint32_t n);
/* lo..hi（含两端）之间的整数；hi < lo 时返回 lo。 */
int32_t gw_rng_range(gw_rng *rng, int32_t lo, int32_t hi);

GW_EXTERN_C_END

#endif
