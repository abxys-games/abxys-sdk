/* Common definitions of the SDK: fixed-width types, static assertions and the ABI version. Included by both
 * games and the system.
 * Rules (docs/sdk-and-abi.md): only fixed-width types; layout and alignment are fixed; fields are only
 * appended, never reordered. */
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

/* ABI version. There is no compatibility guarantee before the official release: a change raises the version, and old
 * game packages are compiled again (docs/sdk-and-abi.md). */
#define GW_ABI_MAJOR 2u
#define GW_ABI_MINOR 21u

/* Profiles (docs/sdk-and-abi.md): declared by the game in its manifest and written into the
 * header of the game package. */
#define GW_TIER_CLASSIC 0u /* Classic profile: 320x240, also runs on MCU handhelds such as G&W */
#define GW_TIER_MODERN  1u /* Modern profile: 240 high, width given by the device, 32-bit color, more buttons; runs
                            * only on modern handhelds */

/* Architecture profiles (docs/sdk-and-abi.md). 0 means independent of the architecture. */
#define GW_PROFILE_ANY        0u
#define GW_PROFILE_ARMV7EM_DP 1u
#define GW_PROFILE_AARCH64    2u

/* Check the size of structures that contain pointers only on 32-bit targets; pointers are 64 bits on the desktop, so
 * the layout differs but the shape is the same. */
#if UINTPTR_MAX == 0xFFFFFFFFu
#define GW_TARGET_ILP32 1
#else
#define GW_TARGET_ILP32 0
#endif

#endif
