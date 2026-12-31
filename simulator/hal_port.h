/* Compile-time parameters of the platform interface (included by hal/hal.h). On the desktop, data needs no special
 * placement, and the screen may be larger than the picture.
 * By default the game is statically linked with the system (the desktop program compiled by gw). When cross-compiling
 * into a Linux program that loads code from the game package (tests/aarch64), the compile options define
 * HAL_STATIC_GAME as 0 and HAL_PROFILE as the machine's architecture profile. */
#ifndef GW_HOST_HAL_PORT_H
#define GW_HOST_HAL_PORT_H

#define HAL_BULK_BSS
#ifndef HAL_STATIC_GAME
#define HAL_STATIC_GAME 1
#endif
#if !HAL_STATIC_GAME
/* Snapshots for rollback in online matches (the libretro core, the Android app); pages never written take no memory */
#define HAL_ROLLBACK_MEMORY (64u * 1024u * 1024u)
#endif
#ifndef HAL_PROFILE
#define HAL_PROFILE GW_PROFILE_ANY
#endif
#define HAL_SCALED_SCREEN 1
#define HAL_WIFI 1 /* --wifi of the launcher draws the settings page with a simulated Wi-Fi (launcher.c) */

#endif
