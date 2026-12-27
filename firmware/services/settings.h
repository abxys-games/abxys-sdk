/* System settings: stored on the TF card in /system/settings.a and settings.b, two A/B copies in the same format as
 * save data (sdk/src/core/gw_save.c). */
#ifndef GWGO_SETTINGS_H
#define GWGO_SETTINGS_H

#include <stdint.h>

#define SETTINGS_VERSION 1u

typedef struct settings {
    uint32_t version;   /* SETTINGS_VERSION; the defaults are used when another version is read */
    uint8_t volume;     /* master volume, 0-255 */
    uint8_t brightness; /* backlight level, 0 .. hal_device_info()->backlight_levels - 1 */
    uint8_t auto_sleep; /* auto sleep: 0 is the default (5 minutes), 1..SETTINGS_AUTO_SLEEP_CHOICES are Off,
                         * 1, 3, 5, 10, 30 minutes */
    uint8_t music;      /* music volume: 0 is the default (level 6), 1..11 are levels 0-10 */
    uint8_t sfx;        /* sound effects volume: 0 is the default (level 10), 1..11 are levels 0-10 */
    uint8_t filter;     /* upscaling filter: SETTINGS_FILTER_*, 0 is sharp */
    uint8_t language;   /* the language games show: GW_LANG_*, 0 is English; system level only */
    uint8_t rumble_off; /* rumble: 0 is on (the default), 1 is off; system level only */
    uint8_t tv_output;  /* picture on a TV: a value of hal_tv_output, 0 is 1080p filling the height (the
                         * default); system level only */
    uint8_t tv_screen;  /* the handheld's screen while a TV is connected: 0 is off (the default), 1 is
                         * on; system level only */
    uint8_t reserved[2];
} settings;

/* Settings have two levels (docs/launcher.md). settings is the system level: it is what the launcher's settings
 * change, and the default for the launcher and all games.
 * settings_enter_game is called when a game is run. From then on, volume, music, sound effects, brightness and
 * upscaling filter use the game's own values first (changed by the system menu and the volume keys in the game,
 * stored per game in /system/games/<id>.a and .b), and items never changed there follow the system level.
 * settings_save then only writes this game's copy.
 * The level functions below read and change values by this rule. Auto sleep is system level only. */
void settings_enter_game(const char *id);
/* Returns 1 in a game (after settings_enter_game was called). */
int settings_in_game(void);
/* The current volume, 0-255 (in a game, the game level first). */
uint8_t settings_volume(void);

/* Reads the settings from the TF card (it must be mounted); uses the defaults when there are none or they are
 * invalid. Returns 1 when they were read from the card, 0 when the defaults were used. */
int settings_load(void);
/* The current settings. They can be changed directly; call settings_save afterwards. */
settings *settings_get(void);
/* Writes back to the TF card; returns 0 on success. */
int settings_save(void);
/* Sets the backlight from the current settings (called after the screen is lit and after waking up). */
void settings_apply_brightness(void);
/* When the battery is low (running on battery, below 20%), the actual backlight is 1-2 levels darker than the
 * setting; see settings_backlight_level. The power service regularly tells it whether the battery is low. Returns 1
 * when the state changed, and the caller then sets the backlight again. */
int settings_set_low_battery(int low);
/* The actual backlight level (counted from 1). Normally it is the level in the settings. With a low battery, level 5
 * and above are 2 levels darker, level 4 goes down to level 3, and level 3 and below do not change. If the player
 * changes the brightness while the battery is low, that value is used as it is. */
uint32_t settings_backlight_level(void);

/* Levels in the UI: volume 0-10 (0 is mute), brightness 1-10. Setting the brightness takes effect immediately. */
#define SETTINGS_VOLUME_LEVELS 10u
uint32_t settings_volume_level(void);
void settings_set_volume_level(uint32_t level);
uint32_t settings_brightness_level(void);
void settings_set_brightness_level(uint32_t level);
/* Separate volumes for music and sound effects: levels 0-10 (0 is mute). The defaults are level 6 for music and level
 * 10 for sound effects, so that effects are louder than the background music and are not drowned by it.
 * They are multiplied in before the master volume (gwm_set_gains of the mixer); *_gain is 0..256. */
#define SETTINGS_MUSIC_DEFAULT   6u
#define SETTINGS_SFX_DEFAULT 10u
uint32_t settings_music_level(void);
void settings_set_music_level(uint32_t level);
uint32_t settings_sfx_level(void);
void settings_set_sfx_level(uint32_t level);
uint32_t settings_music_gain(void);
uint32_t settings_sfx_gain(void);

/* Upscaling filter (docs/launcher.md): the effect when classic-profile games are shown scaled up; sharp by default.
 * The left and right keys step through the choices (dir is 1 or -1) and stop at the ends. */
enum { SETTINGS_FILTER_SHARP, SETTINGS_FILTER_SCANLINES, SETTINGS_FILTER_LCD, SETTINGS_FILTERS };
uint32_t settings_filter(void);
const char *settings_filter_name(void);
void settings_step_filter(int32_t dir);

/* Graphics (docs/launcher.md): game level only. Best, the default, is the highest layer this game can use on this
 * device (screen modes in gw_api.h); Pixel is the ordinary pixel picture. The left and right keys step through the
 * choices and stop at the ends; in the launcher nothing changes. */
enum { SETTINGS_GRAPHICS_BEST, SETTINGS_GRAPHICS_PIXEL, SETTINGS_GRAPHICS };
uint32_t settings_graphics(void);
const char *settings_graphics_name(void);
void settings_step_graphics(int32_t dir);

/* Language (docs/launcher.md): games read it with gw_language() (GW_LANG_*). System level only, English by default;
 * the left and right keys step through the choices and stop at the ends. When the platform gives a language
 * (hal_device.language: the libretro core follows RetroArch, the Host Runtime has --language), that one is used and
 * the item is not in the settings. */
#define SETTINGS_LANGUAGES 2u
uint32_t settings_language(void);
void settings_step_language(int32_t dir);
/* Returns 1 when the platform gives the language. */
int settings_language_fixed(void);

/* Rumble (Vibration in docs/launcher.md): system level only, on by default. settings_rumble says whether the game's
 * rumble can reach the motor now: 0 when the device has no motor, always 1 when it is left to someone else
 * (hal_device.rumble is 2). */
int settings_rumble(void);
void settings_set_rumble(int on);

/* Picture on a TV (TV output in docs/launcher.md): system level only. The value (see hal_tv_output), the text in the
 * UI ("1080p"), and stepping with the left and right keys (dir is 1 or -1; stops at the ends). */
#define SETTINGS_TV_OUTPUTS 2u
uint32_t settings_tv_output(void);
const char *settings_tv_output_name(void);
void settings_step_tv_output(int32_t dir);
/* Whether the handheld's screen stays on while a TV is connected (Handheld screen in docs/launcher.md): system level
 * only, off by default. */
int settings_tv_screen(void);
void settings_set_tv_screen(int on);

/* Auto sleep: how long without a key press before going to sleep (milliseconds; 0 is never), the text in the UI ("5
 * min", "Off"), and stepping with the left and right keys (dir is 1 or -1). */
#define SETTINGS_AUTO_SLEEP_CHOICES 6u
uint32_t settings_auto_sleep_ms(void);
const char *settings_auto_sleep_name(void);
void settings_step_auto_sleep(int32_t dir);

#endif
