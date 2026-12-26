/* SDK 公共定义：定宽类型、静态断言和 ABI 版本。游戏和系统都包含它。
 * 规则见 docs/sdk-and-abi.md：只用定宽类型，布局和对齐固定，字段只追加不重排。 */
#ifndef GW_COMMON_H
#define GW_COMMON_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define GW_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#define GW_EXTERN_C_BEGIN extern "C" {
#define GW_EXTERN_C_END }
#else
#define GW_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#define GW_EXTERN_C_BEGIN
#define GW_EXTERN_C_END
#endif

/* ABI 版本。正式发布前不保证兼容：改动后升版本，旧的游戏包重新编译（规则见 docs/sdk-and-abi.md 的“兼容性”）。 */
#define GW_ABI_MAJOR 2u
#define GW_ABI_MINOR 16u

/* 档位（见 docs/sdk-and-abi.md 的“档位”）：游戏在清单里声明，写进游戏包的文件头。 */
#define GW_TIER_CLASSIC 0u /* 经典档：320×240，G&W 等 MCU 掌机也能运行 */
#define GW_TIER_MODERN  1u /* 现代档：高 240、宽度由设备给出，32 位颜色，更多按键；只在现代掌机上运行 */

/* 架构档案（见 docs/sdk-and-abi.md）。0 表示与架构无关。 */
#define GW_PROFILE_ANY        0u
#define GW_PROFILE_ARMV7EM_DP 1u
#define GW_PROFILE_AARCH64    2u

/* 只在 32 位目标上检查含指针结构的大小；桌面端指针是 64 位，布局不同但形状一致。 */
#if UINTPTR_MAX == 0xFFFFFFFFu
#define GW_TARGET_ILP32 1
#else
#define GW_TARGET_ILP32 0
#endif

#endif
