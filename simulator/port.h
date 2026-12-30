/* The interface of the Host Runtime's port layer (port.c) for the entry programs: host.c runs a single game,
 * launcher.c runs the launcher. The child process of platforms/hosted/ (the libretro core) uses it too. */
#ifndef GW_HOST_PORT_H
#define GW_HOST_PORT_H

#include <stdint.h>

#include "hal/hal.h"

#define PORT_SCRIPT_MAX 64u

/* State kept across a "restart". launcher.c puts it in memory shared by the parent and child processes; host.c does
 * not restart and uses an ordinary static variable. */
typedef struct port_shared {
    uint64_t clock_us;               /* the virtual clock: only advances in hal_delay_ms and hal_display_show */
    uint32_t script[PORT_SCRIPT_MAX]; /* the keys to press, one after another */
    uint32_t script_len;
    uint64_t script_start;           /* when the first key starts */
    uint32_t hold_key;               /* the hold action: the keys held from hold_from to hold_until */
    uint64_t hold_from, hold_until;
    uint32_t boot_len;               /* boot arguments; 0 means none */
    uint8_t boot_args[240];
    uint8_t plugged;                 /* the script has plugged in the power (plug, unplug): reports charging
                                      * when --battery is given */
    uint8_t battery;                 /* the battery level set by the script (battery:N) plus 1; 0 means not changed */
    uint8_t rumble;                  /* motor strength in this frame (hal_rumble): the shell of the libretro core
                                      * reads it and passes it to RetroArch */
} port_shared;

/* Command-line options for device parameters (passed by gw from the device description file; without them the values
 * are those of gnw-zelda):
 *   --screen WxH        size of the screen in pixels
 *   --width W           modern-profile picture width (240-427); without it the device cannot run the modern profile
 *   --buttons MASK      which game buttons the device has (GW_BUTTON_* bit mask, hexadecimal)
 *   --game-ram BYTES    size of the game area (the launcher uses it for the game library and the cover cache)
 *   --today DAYS        date of the daily run (hal_utc_day: days since 1970-01-01, 0 is unknown); without it the
 *                       computer's clock is used
 *   --rumble on|pass    has a rumble motor: with on the settings have Vibration (previewing the RG34XX); pass leaves it
 *                       to someone else (the libretro core passes it to RetroArch); without it there is no motor
 * When it is one of these options, records it and returns 1; otherwise returns 0. Call it before port_init. */
int port_option(const char *name, const char *value);

/* Starts using the port layer. card is the root directory of the card (all paths of the file interface are under
 * it); when it is NULL, paths are used as they are, except that "@saves" is replaced by save_dir. When frame_prefix
 * is non-zero, "[frame N] " is put in front of every log line. When clock_audio is non-zero, audio is taken as the
 * virtual clock advances (like the audio interrupt on the device; used by the launcher); when it is 0, the caller
 * takes it with port_audio. */
void port_init(port_shared *shared, const char *card, const char *save_dir, int frame_prefix, int clock_audio);
/* With clock_audio, writes the audio taken (22050 Hz, mono, 16-bit, native byte order) to fd (gw launcher --audio). */
void port_audio_out(int fd);
/* The next save "loses power" when it has written this percentage: the process ends with exit code 75. */
void port_powercut(int percent);
/* Gets n audio samples (silence when audio has not started). */
void port_audio(int16_t *out, uint32_t n);
/* Presses these keys next (HAL_KEY_* bit masks): each is released for 60 ms and then held for 60 ms. */
void port_press(const uint32_t *keys, uint32_t n);
/* After the queued keys, holds keys for this long (virtual time), then releases them. */
void port_hold(uint32_t keys, uint64_t us);
/* All queued keys have been pressed. */
int port_keys_done(void);
/* Keys now come from fn (the libretro core: the keys RetroArch reads each frame) instead of the script. */
void port_keys_from(uint32_t (*fn)(void));
/* With a card directory, files whose path starts with prefix + "/" are redirected to dir (the libretro core mounts
 * the directory of the content at "/content" and that of the core at "/core"); at most two. */
void port_mount(const char *prefix, const char *dir);
/* The framebuffer being shown (the argument of the last hal_display_show): one 0x00RRGGBB for
 * each pixel of the screen. */
const uint32_t *port_shown(void);
/* How many times a framebuffer has been shown (hal_display_show and hal_display_on each count once): when it has not
 * changed, the picture is the same as at the last look (the libretro core uses this to submit duplicate frames). */
uint32_t port_show_count(void);
/* Calls fn each time the virtual clock has advanced (launcher.c uses it to notice that the UI is idle). */
void port_on_tick(void (*fn)(void));
/* A GPU: hal_gpu and the others are passed on to these. show is called before the clock advances. NULL: there is none. */
typedef struct port_gpu {
    struct gwr_gpu_frame *(*frame)(uint32_t *life);
    int (*run)(void);
    void (*show)(uint32_t x, uint32_t y);
    hal_gpu_result (*done)(void);
} port_gpu;
void port_gpu_from(const port_gpu *gpu);
/* Calls fn on restart, power off and return to another system (it does not return): kind is PORT_RESTART,
 * PORT_POWER_OFF or PORT_EXIT. */
enum { PORT_RESTART = 80, PORT_POWER_OFF = 81, PORT_EXIT = 82 };
void port_on_exit(void (*fn)(int kind));

#endif
