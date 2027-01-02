/* Platform interface: the portable upper layers (firmware/apps, firmware/services, firmware/runtime) access the
 * hardware only through this file, and the port layer of every platform implements it (the one for G&W is in
 * platforms/gnw-zelda/port/).
 * The design is described in docs/architecture.md. */
#ifndef GWGO_HAL_H
#define GWGO_HAL_H

#include <stdint.h>

#include "gw/gw_api.h"
#define HAL_HD_MEMORY_MAX (1024u * 1024u * 1024u)
/* Compile-time parameters, one set per port layer:
 *   HAL_BULK_BSS: where to place large blocks of system data (asset directory, music queue); written before the
 *     variable definition. Platforms that need no special placement define it as empty.
 *   HAL_PROFILE: the architecture profile of this device (GW_PROFILE_*); the loader only loads the code section of this
 *     profile.
 *   HAL_STATIC_GAME: 1 means the game is statically linked with the system (Host Runtime) and the loader does not
 *     load code; 0 means code is loaded from the game package.
 *   HAL_SCALED_SCREEN: 1 means the screen can be larger than the picture, and the screen service keeps one more buffer
 *     of the size of the picture for enlarging it; 0 means the screen has the size of the picture.
 *   HAL_MENU_KEY_NAME: the name shown in on-screen hints for the key that opens the system menu (HAL_KEY_MENU); "GAME",
 *     as on G&W, if not defined.
 *   HAL_WIFI: 1 compiles in the Wi-Fi page of the settings and the on-screen keyboard (apps/wifi.c, keyboard.c; whether
 *     there is Wi-Fi is asked from the platform at run time); 0 if not defined.
 *   HAL_DRAW_PARTS: 1 counts the draw cost separately by way of drawing and by asset (gw test and gw run on the desktop
 *     use it to report the most expensive items); 0 if not defined.
 *   HAL_SPARE_BSS: where to put large buffers that need not be cleared to zero (the input recording in developer mode);
 *     like ordinary variables if not defined. On G&W, DTCM and AHB SRAM are almost full.
 *   HAL_AUDIO_LATENCY_MS: about how many milliseconds pass between mixing into the audio buffer and the sound coming
 *     out of the speaker (the average length of the output buffer); 0 if not defined. music_position subtracts it, so
 *     it gives the position that can be heard.
 *   HAL_ROLLBACK_MEMORY: how many bytes of memory hold the snapshots for rollback in online matches (apps/rollback.c);
 *     0 if not defined, and matches on this platform then run in lockstep. */
#include "hal_port.h"
#ifndef HAL_SPARE_BSS
#define HAL_SPARE_BSS
#endif

#ifndef HAL_AUDIO_LATENCY_MS
#define HAL_AUDIO_LATENCY_MS 0
#endif

#ifndef HAL_DRAW_PARTS
#define HAL_DRAW_PARTS 0
#endif
#ifndef HAL_WIFI
#define HAL_WIFI 0
#endif

#ifndef HAL_ROLLBACK_MEMORY
#define HAL_ROLLBACK_MEMORY 0
#endif

#ifndef HAL_MENU_KEY_NAME
#define HAL_MENU_KEY_NAME "GAME"
#endif

/* ---- Device parameters: from the device description file (platforms/<platform>/profile.json) ---- */

typedef struct hal_device {
    uint16_t screen_width, screen_height; /* Size of the frame buffer in pixels */
    uint8_t display_bpp;                  /* Bytes per pixel of the frame buffer: 2 is RGB565, 4 is 0x00RRGGBB */
    uint16_t modern_width;                /* Width of the picture on the modern profile (240-427, see
                                           * docs/sdk-and-abi.md); 0 means the modern profile cannot run */
    uint32_t buttons;                     /* Which game buttons the device has (GW_BUTTON_* bit mask) */
    uint32_t audio_rate;                  /* Sample rate of the audio output */
    uint8_t backlight_levels;             /* Number of backlight levels */
    uint8_t backlight_default;            /* Default level, counted from 0 */
    uint8_t effects;                      /* Effect level (GW_INFO_EFFECTS): 1 basic, 2 enhanced */
    uint8_t auto_sleep;                   /* 1 means the system goes to sleep by itself after some time without a button
                                           * press, and the power button puts it to sleep (docs/launcher.md); 0 leaves
                                           * this to someone else (RetroArch in the libretro core) */
    uint8_t no_sleep;                     /* 1 means there is no manual sleep and the settings do not show Sleep (the
                                           * libretro core, when the system gave no command for sleeping) */
    uint8_t no_power_off;                 /* 1 means gwgo cannot turn the device off (an app inside another system) and
                                           * the settings do not show Power off */
    uint8_t language;                     /* Language given by the platform: 0 means none (the settings have Language),
                                           * 1 + GW_LANG_* is the given one (the libretro core follows RetroArch;
                                           * --language of the Host Runtime) */
    uint8_t rumble;                       /* Rumble motor (Vibration in docs/launcher.md): 0 none, hal_rumble does
                                           * nothing; 1 present, the settings have Vibration; 2 left to someone else
                                           * (the libretro core leaves it to RetroArch), not in the settings */
    uint8_t tv_output;                    /* 1 means a TV can be connected (HDMI) and the settings have TV output
                                           * (docs/launcher.md) */
    uint32_t draw_budget;                 /* Draw budget per frame at 60 frames per second (for the unit of the draw
                                           * cost see sdk/src/core/gw_render.h) */
    uint8_t live_budget;                  /* 1 means draw_budget was measured on this machine (platforms/hosted/speed.c)
                                           * and goes down when frames take too long (runtime/pace.h) */
    uint32_t effects_fixed;               /* 0: the budget decides which effects of a game are on (runtime/effects.h).
                                           * Otherwise EFFECTS_FIXED and one bit for each one that is on (gw test) */
#define EFFECTS_FIXED (1u << 31)
    uint8_t draw_costs;                   /* Which set of weights is used to count the draw cost (GWR_COSTS_*,
                                           * draw_costs in the device description file) */
    uint8_t *game_area;                   /* Game area: holds the code, data, BSS and heap of the game; while the
                                           * launcher runs, it borrows this area for the game library */
    uint32_t game_area_size;
    uint32_t game_stack_max;              /* Upper limit of the game's stack */
    /* HD memory (runtime/api.c), only where HAL_SCALED_SCREEN is 1. hd_memory_max bytes of addresses are set aside at
     * hd_memory, HAL_HD_MEMORY_MAX if possible; pages never written take no memory. hd_memory_share is how much of the memory
     * of this machine a game may fill, about a quarter; a game always gets at least what its screen needs, so 0 (the
     * desktop, where gw test checks that games fit) means just that. */
    uint8_t *hd_memory;
    uint32_t hd_memory_max;
    uint32_t hd_memory_share;
    const char *id;                       /* id in the device description (sys->device in gw_api.h), e.g. "rg34xx" */
    const char *model, *player;           /* What /system/handheld.json calls this device and this kind of gwgo
                                           * (docs/device-api.md); NULL means id and "gwgo" */
    const char *host;                     /* When gwgo runs inside another system, the name of that system (libretro
                                           * core: given by the start script, e.g. "muOS"), and the settings have one
                                           * more item, Back to <name>; NULL means our own system */
    const char *handheld, *host_version;  /* When running inside another system: the model as that system names it, and
                                           * the version of that system (given by the start script); NULL means none */
    uint8_t card_games;                   /* 1 means unsigned games copied to the card from a computer can run directly
                                           * (G&W); devices with a sandbox accept them too. Written to
                                           * /system/handheld.json */
    uint8_t stock_system;                 /* 1 means the original system is also on this machine (dual system on G&W);
                                           * the settings then have one more item, Original system, which after
                                           * confirmation calls hal_exit to restart into the original system */
} hal_device;

const hal_device *hal_device_info(void);
/* The CPU frequency actually in effect (shown on the system information page). */
uint32_t hal_cpu_hz(void);

/* ---- Display ---- */

/* Frame buffers (screen_width x screen_height pixels; for the format see display_bpp): always present for i = 0 and 1.
 * A platform with a third one returns it for i = 2, and the screen service then rotates through all three (RG34XX: the
 * TV and the screen do not refresh in sync, see docs/target-rg34xx.md); otherwise returns NULL. */
void *hal_display_buffer(uint32_t i);
/* Turn on the screen and show fb; called again after waking from sleep. Returns 0 on success, otherwise the number of
 * the step that failed. */
int hal_display_on(const void *fb);
/* Switch to fb at the next vertical blank and wait until the switch is done (at most about one frame). */
void hal_display_show(const void *fb);
/* Use the time spent waiting for the screen to refresh: while hal_display_show waits, it calls fn repeatedly as long as
 * there is enough time before the refresh for one small job (6 ms on G&W); fn returns 0 when there is nothing left to
 * do. Used to read more of the music stream without taking time from the frames of the game. Platforms that do not
 * support it do nothing (the upper layer has another way as a fallback). Pass NULL to cancel. */
void hal_display_idle(int (*fn)(void));
/* Backlight level, 0 to backlight_levels - 1. */
void hal_backlight(uint32_t level);
/* Rumble: called once per frame while a game runs, with the motor strength for this frame, 0-255 (0 stops it; the
 * setting is already multiplied in). For a motor that can only be switched on and off, the platform switches it on more
 * or less often according to the strength (RG34XX). Platforms without a motor (hal_device.rumble is 0) do nothing. On
 * sleep, restart and power-off the platform stops the motor itself. */
void hal_rumble(uint32_t strength);
/* Settings for a connected TV (devices whose hal_device.tv_output is 1; TV output and Handheld screen in
 * docs/launcher.md): mode 0 is 1080p and 1 is 720p, both fill the height; if screen_on is 0, the backlight of the
 * handheld's screen is off while a TV is connected. Called at startup after the settings are read, and when a setting
 * changes; the platform handles plugging and unplugging the TV and switching the output itself. Platforms without TV
 * output do nothing. */
void hal_tv_output(uint32_t mode, int screen_on);
/* The screen size has to change (only on platforms that fix the size at startup: RG34XX is 16:9 when only the TV is
 * used, docs/target-rg34xx.md): HAL_DISPLAY_RESTART means that on system screens (not in a game) the system restarts to
 * the main menu to change the size, and in a game it waits until the game exits; HAL_DISPLAY_GONE means the current
 * picture can no longer be seen (the TV was unplugged), and in a game it also saves and returns to the main menu, as
 * when exiting the game. Other platforms return 0. */
enum { HAL_DISPLAY_RESTART = 1, HAL_DISPLAY_GONE = 2 };
uint32_t hal_display_stale(void);

/* ---- Buttons ---- */

/* The low 16 bits are the game buttons, with the same values as GW_BUTTON_*; the system keys are in the high bits, and
 * games cannot read them. */
enum {
    HAL_KEY_UP = GW_BUTTON_UP,
    HAL_KEY_DOWN = GW_BUTTON_DOWN,
    HAL_KEY_LEFT = GW_BUTTON_LEFT,
    HAL_KEY_RIGHT = GW_BUTTON_RIGHT,
    HAL_KEY_A = GW_BUTTON_A,
    HAL_KEY_B = GW_BUTTON_B,
    HAL_KEY_START = GW_BUTTON_START,
    HAL_KEY_SELECT = GW_BUTTON_SELECT,
    HAL_KEY_X = GW_BUTTON_X,
    HAL_KEY_Y = GW_BUTTON_Y,
    HAL_KEY_L1 = GW_BUTTON_L1,
    HAL_KEY_R1 = GW_BUTTON_R1,
    HAL_KEY_L2 = GW_BUTTON_L2,
    HAL_KEY_R2 = GW_BUTTON_R2,
    HAL_KEY_MENU = 1u << 16,  /* Opens the system menu (GAME on G&W) */
    HAL_KEY_POWER = 1u << 17,
    HAL_KEY_VOL_UP = 1u << 18,   /* Volume keys (RG34XX): change the system volume and show the volume indicator, not
                                  * passed to the game; devices without volume keys never report them */
    HAL_KEY_VOL_DOWN = 1u << 19,
    HAL_KEY_AWAY = 1u << 20,     /* The player has gone elsewhere (gwgo runs inside another system, which has put it in
                                  * the background), held until the player is back: a game stops at the system menu, or where
                                  * it is when it pauses by itself on waking up; does nothing anywhere else, and
                                  * unlike HAL_KEY_MENU it never closes a menu */
};
#define HAL_KEY_GAME_MASK 0xFFFFu

/* Bit mask of the buttons held down now. */
uint32_t hal_keys(void);

/* ---- Time ---- */

/* Milliseconds since power-on (advances every 10 ms on G&W). */
uint32_t hal_millis(void);
void hal_delay_ms(uint32_t ms);
/* Today (UTC) as the number of days since 1970-01-01, for the daily run (docs/records.md); returns 0 if there is no
 * clock that can be trusted: always 0 on G&W, and also 0 on a Linux handheld whose clock is earlier than 2026 (never
 * set). */
uint32_t hal_utc_day(void);
#define HAL_DAY_SANE 20454u /* 2026-01-01: a clock earlier than this has never been set */
/* High-resolution counter (CPU cycles on G&W), only for timing while debugging and for random seeds. */
uint32_t hal_cycles(void);
/* Monotonic microseconds (wraps around; only for the difference over a short time), used to measure the time each frame
 * takes. */
uint32_t hal_micros(void);
#if HAL_SCALED_SCREEN
/* Into how many bands the drawing of a frame is split (runtime/draw.h); 0: the game draws directly. Asked every frame. */
uint32_t hal_draw_bands(void);
/* Calls fn once for each band and returns when all are done; the calls may come from several threads at the same time. */
void hal_draw_run(void (*fn)(uint32_t band), uint32_t bands);

/* A GPU that carries out instructions (gw_gpu.h), possibly in another process. They are put into the frame returned here;
 * NULL: there is none. life is different each time everything on the GPU has been lost. Asked every frame. */
struct gwr_gpu_frame *hal_gpu(uint32_t *life);
/* Carry out what is in the frame, and wait until that is done. 0, or -1 if it could not be done. */
int hal_gpu_run(void);
/* Like hal_display_show, but shows the screen that the GPU has drawn, with its top left corner at (x, y) and black around
 * it. Before that, what is in the frame is carried out (once, however often it is shown). */
void hal_gpu_show(uint32_t x, uint32_t y);
/* What became of the last frame handed over by hal_gpu_show; each one is reported once. */
typedef struct {
    int state;       /* 0: none was handed over since the last call; 1: carried out; -1: could not be */
    int late;        /* the GPU had not even finished the frame before it by then */
    uint32_t micros; /* what it took the CPU to pass it on */
} hal_gpu_result;
hal_gpu_result hal_gpu_done(void);
#endif
/* Call fn once after ms milliseconds, a safety net for operations of the game that have a time limit; cancels if fn is
 * NULL.
 * fn runs in a callback of the platform (an interrupt on G&W), where the file interface must not be used. */
void hal_deadline(uint32_t ms, void (*fn)(void));
/* Returns 1 while running in the callback of hal_deadline. */
int hal_in_callback(void);

/* ---- Audio output ---- */

/* Callback that fills in n samples (16-bit mono); runs in the audio callback of the platform (a DMA interrupt on
 * G&W). */
typedef void (*hal_audio_fill_fn)(int16_t *dst, uint32_t n);

/* Start playing at rate_hz; from then on fill is called again and again to get samples. Returns 0 on success, -1 if
 * this sample rate is not supported. */
int hal_audio_start(uint32_t rate_hz, hal_audio_fill_fn fill);
void hal_audio_stop(void);
/* Critical section that excludes the audio callback (disables interrupts on G&W); put only a few assignments inside. */
void hal_audio_lock(void);
void hal_audio_unlock(void);

/* ---- Files ---- */

/* Paths start with '/', and the root directory is the storage card. Return value: 0 on success, otherwise one of the
 * error codes below. */
enum {
    HAL_ERR_NOT_FOUND = -1, /* The file or directory does not exist */
    HAL_ERR_EXIST = -2,     /* Already exists */
    HAL_ERR_IO = -3,        /* Any other error */
};

typedef enum {
    HAL_OPEN_READ = 0, /* Read only; the file must exist */
    HAL_OPEN_CREATE,   /* Write: create, or empty it if it exists */
    HAL_OPEN_NEW,      /* Write: create, fail if it exists (HAL_ERR_EXIST) */
    HAL_OPEN_UPDATE,   /* Write: open, create if it does not exist, keep the content */
    HAL_OPEN_APPEND,   /* Write: like HAL_OPEN_UPDATE, positioned at the end */
} hal_open_mode;

/* File and directory objects are allocated by the caller, and their content belongs to the port layer: the size is
 * large enough for the objects of every platform (FIL and DIR of FatFs on G&W). */
typedef struct hal_file {
    uint64_t opaque[75];
} hal_file;
typedef struct hal_dir {
    uint64_t opaque[10];
} hal_dir;

typedef struct hal_dirent {
    char name[256];  /* At the end of the directory, name[0] is '\0' */
    uint32_t size;
    uint32_t mtime;  /* Modification time; the encoding is up to the platform, and it is only used to tell whether a
                      * file has changed */
    uint8_t is_dir;
} hal_dirent;

/* Mount the storage card. Returns 0 on success, otherwise an error code of the platform (for the log). */
int hal_fs_mount(void);
/* Unmount (called before sleep and power-off): finishes the writes to the card. Returns whether it was mounted before.
 * When hal_fs_mount then mounts the same card again, files opened before the unmount can still be read and written (the
 * game package, the music stream and the recording stay open across sleep). */
int hal_fs_unmount(void);
/* Name of the file system type ("FAT32", "exFAT" and so on); returns "none" if not mounted. */
const char *hal_fs_type(void);
/* Free and total capacity, in MB. */
int hal_fs_usage(uint32_t *free_mb, uint32_t *total_mb);

int hal_file_open(hal_file *f, const char *path, hal_open_mode mode);
int hal_file_close(hal_file *f);
/* *done is the number of bytes actually read or written; reaching the end of the file is not an error. */
int hal_file_read(hal_file *f, void *buf, uint32_t len, uint32_t *done);
int hal_file_write(hal_file *f, const void *buf, uint32_t len, uint32_t *done);
int hal_file_seek(hal_file *f, uint32_t offset);
uint32_t hal_file_tell(hal_file *f);
uint32_t hal_file_size(hal_file *f);
/* Returns only after the data is written to the card, so it survives a power loss. This can take more than a hundred
 * milliseconds on the device, so it is not used while a game runs. */
int hal_file_sync(hal_file *f);
/* Returns once the data is handed to the system, without waiting until it is on the card: it survives a crash of the
 * program, but a power loss can lose the last few tens of seconds. On a platform with no system to write it out (G&W)
 * it is the same as hal_file_sync. */
int hal_file_flush(hal_file *f);

int hal_dir_open(hal_dir *d, const char *path);
int hal_dir_read(hal_dir *d, hal_dirent *out);
int hal_dir_close(hal_dir *d);

int hal_mkdir(const char *path);
int hal_remove(const char *path);
int hal_rename(const char *from, const char *to);

/* ---- Restart and boot arguments ---- */

#define HAL_BOOT_ARGS_MAX 240u

/* Restart the system with boot arguments (a soft reset on G&W); does not return. len is at most HAL_BOOT_ARGS_MAX. */
__attribute__((noreturn)) void hal_restart(const void *args, uint32_t len);
/* Take the boot arguments and clear them: writes at most size bytes and returns the length of the arguments; returns 0
 * if there are none. */
uint32_t hal_boot_args_take(void *out, uint32_t size);

/* ---- Crash records ---- */

/* Record the game that is running (set before its entry point is called); the crash report uses it to convert the PC
 * into an offset inside the game. */
void hal_crash_set_game(const char *id, uintptr_t base, uint32_t size);
void hal_crash_clear_game(void);
#define HAL_CRASH_TEXT_MAX 1024u
/* If the last run left a crash record, writes the text of the report to text (at least HAL_CRASH_TEXT_MAX bytes),
 * clears the record and returns the length of the text; returns 0 if there is none. */
uint32_t hal_crash_take(char *text);

/* ---- Stack usage ---- */

/* Fill the stack with a pattern from the current stack pointer down to its bottom (called before a game starts).
 * Afterwards hal_stack_peak returns the largest number of bytes used below this point, including the game and the
 * system functions it calls. Platforms that do not support it (the desktop) do nothing, and hal_stack_peak returns
 * 0. */
void hal_stack_mark(void);
uint32_t hal_stack_peak(void);

/* ---- Game code ---- */

/* Called after code and data have been written to [addr, addr + len) and before they are executed (flushes the caches
 * on G&W). The first text bytes are instructions: in the sandbox they are read-only and executable from now on, and no
 * other memory can become executable any more. 0 means success. */
int hal_code_ready(void *addr, uint32_t len, uint32_t text);

/* ---- Sandbox (docs/sandbox.md): Linux handhelds. On platforms without a sandbox, hal_sandbox_supported returns 0 and
 * the others are not called. ---- */

int hal_sandbox_supported(void);
/* Call fn in a process that is thrown away afterwards, and get back its return value and what it wrote to reason.
 * Reason: fn reads the account token, which must not stay in the memory a game is loaded into later. */
int hal_sandbox_judge(int (*fn)(const char *path, char *reason, uint32_t cap), const char *path, char *reason, uint32_t cap);
/* Split into two processes; called before threads such as audio are started. Returns 0 in the one inside the sandbox;
 * returns a negative number on failure, and the game then cannot run. */
int hal_sandbox_start(const char *path, const char *id);
/* Called after the screen and the sound are open and before the code of the game is read in: from here on, only files
 * that are already open can be read and written. 0 means it is locked. */
int hal_sandbox_lock(void);
int hal_sandbox_active(void); /* This process is in the sandbox */
uint32_t hal_sandbox_seconds(void); /* In the sandbox: seconds since this launch of the game, by the clock of the
                                     * process outside (sleep and standby do not count) */

/* The online match of a game in the sandbox (apps/online.h): asks the process outside, which talks to the match server,
 * to do op, and returns its answer. Both sides exchange data in the block, ONLINE_BLOCK_BYTES of shared memory that the
 * game can write as well. */
int32_t hal_sandbox_online(uint32_t op, uint32_t arg);
void *hal_sandbox_online_block(void);

/* How long the frames of one launch took (docs/device-api.md, plays). frames is 0 when there is nothing to report. */
typedef struct {
    uint32_t frames, slow; /* slow: update and drawing together took longer than one frame */
    uint32_t work, p99;    /* update and drawing, in microseconds: the average, and what 99 of 100 frames stay within */
    uint32_t draw, render; /* averages per frame: draw units, and the microseconds it took to draw them */
    uint32_t path;         /* how most frames were drawn: 0 directly, 1 to 8 in this many bands, 100 by the GPU */
    uint32_t budget;       /* the draw budget at the end, for 60 frames per second; 0 when it cannot change */
    uint32_t height;       /* of the picture the game drew, in pixels: a machine that is too slow gets a smaller one */
} hal_run_times;
/* Where the game leaves them when it exits: memory shared with the process outside, which must not trust it. Without
 * a sandbox, any memory. */
hal_run_times *hal_run_times_shared(void);

/* ---- Power ---- */

typedef enum {
    HAL_CHARGE_DISCHARGING = 0, /* On battery */
    HAL_CHARGE_CHARGING,
    HAL_CHARGE_FULL,
    HAL_CHARGE_NO_BATTERY,
} hal_charge;

typedef struct hal_battery {
    int32_t raw;      /* Raw sample value of the platform, -1 if sampling failed */
    uint32_t percent; /* 0-100 */
    hal_charge charge;
} hal_battery;

void hal_battery_read(hal_battery *out);
/* Sleep until the user presses the power button. Stop the audio and unmount the storage card before calling; after it
 * returns, the screen, the storage card and the audio all have to be opened again. */
void hal_sleep(void);
/* Connected standby (Auto sleep in docs/launcher.md): if on is 1, turns off the backlight and lowers the CPU to its
 * lowest frequency while the network stays connected; if 0, goes back to normal (the caller turns the backlight on
 * again according to the settings). Platforms without remote debugging do nothing. */
void hal_standby(int on);
/* Lease for remote use (docs/target-rg34xx.md): an AI agent holds it while it uses the device through the tunnel, and
 * during that time the device does not go to sleep by itself or enter standby (the power button works as usual).
 * Returns 1 if there is a lease now that has not expired. Platforms without remote debugging return 0. */
int hal_remote_awake(void);
/* Reasons of the platform itself to wake from standby: returning 1 ends standby (RG34XX: a TV was plugged in or
 * unplugged). Platforms without any return 0. */
int hal_standby_wake(void);
/* Power off; pressing the power button then starts from the beginning. Stop the audio and unmount the storage card
 * before calling. */
__attribute__((noreturn)) void hal_power_off(void);
/* Exit gwgo and return to the system it runs in (platforms whose hal_device.host is not NULL; the libretro core asks
 * RetroArch to close the content), or restart into the original system (platforms whose hal_device.stock_system is 1).
 * Other platforms never call it, and it is treated as power-off. */
__attribute__((noreturn)) void hal_exit(void);

#endif
