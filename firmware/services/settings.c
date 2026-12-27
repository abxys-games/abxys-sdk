#include "services/settings.h"

#include "gw/gwp.h"
#include "hal/hal.h"
#include "services/log.h"
#include "services/save.h"

#include <string.h>

#define SETTINGS_FILES "/system/settings"
#define GAME_DIR       "/system/games"

static settings current; /* system level */

/* Game level (docs/launcher.md): while a game runs, its own volume, music, sound effects, brightness and upscaling
 * filter, stored in /system/games/<game id>.a and .b. set records which items were changed; items never changed
 * follow the system level. */
#define GAME_SETTINGS_VERSION 1u
enum { SET_VOLUME = 1u, SET_MUSIC = 2u, SET_SFX = 4u, SET_BRIGHTNESS = 8u, SET_FILTER = 16u, SET_GRAPHICS = 32u };
typedef struct game_settings {
    uint32_t version;
    uint8_t set;
    uint8_t volume;     /* 0-255, same as the system level */
    uint8_t music, sfx; /* levels 0-10 */
    uint8_t brightness; /* backlight level, counted from 0 */
    uint8_t filter;     /* SETTINGS_FILTER_* */
    uint8_t graphics;   /* SETTINGS_GRAPHICS_*: game level only */
    uint8_t reserved[5];
} game_settings;
static game_settings game;
static char game_files[sizeof(GAME_DIR) + 2 + GWP_ID_LEN]; /* slash, possibly '~', and the id; an empty string means
                                                            * in the launcher: system level only */

static int own(uint32_t item)
{
    return game_files[0] != 0 && (game.set & item) != 0;
}

void settings_enter_game(const char *id)
{
    log_format(game_files, sizeof(game_files), GAME_DIR "/%s", save_id(id));
    if (save_load_files(game_files, &game, sizeof(game)) != (int32_t)sizeof(game) || game.version != GAME_SETTINGS_VERSION ||
        game.music > SETTINGS_VOLUME_LEVELS || game.sfx > SETTINGS_VOLUME_LEVELS ||
        game.brightness >= hal_device_info()->backlight_levels || game.filter >= SETTINGS_FILTERS ||
        game.graphics >= SETTINGS_GRAPHICS) {
        memset(&game, 0, sizeof(game));
        game.version = GAME_SETTINGS_VERSION;
    }
    log_printf("settings: game %s: volume %u music %u sfx %u brightness %u filter %u (own %x)\n", id,
               (unsigned)settings_volume(), (unsigned)settings_music_level(), (unsigned)settings_sfx_level(),
               (unsigned)(settings_brightness_level() - 1u), (unsigned)settings_filter(), (unsigned)game.set);
}

int settings_in_game(void)
{
    return game_files[0] != 0;
}

static void defaults(void)
{
    memset(&current, 0, sizeof(current));
    current.version = SETTINGS_VERSION;
    current.volume = 127; /* medium volume (level 5 of 10): the handheld's speaker sounds harsh at full volume */
    current.brightness = hal_device_info()->backlight_default;
}

int settings_load(void)
{
    settings s;
    if (save_load_files(SETTINGS_FILES, &s, sizeof(s)) == (int32_t)sizeof(s) && s.version == SETTINGS_VERSION &&
        s.brightness < hal_device_info()->backlight_levels) {
        current = s;
        return 1;
    }
    defaults();
    return 0;
}

settings *settings_get(void)
{
    if (current.version == 0) {
        defaults();
    }
    return &current;
}

int settings_save(void)
{
    int r = hal_mkdir("/system");
    if (r != 0 && r != HAL_ERR_EXIST) {
        return -1;
    }
    if (game_files[0] != 0) { /* what is changed in a game is the game level: only write this game's copy */
        r = hal_mkdir(GAME_DIR);
        if (r != 0 && r != HAL_ERR_EXIST) {
            return -1;
        }
        return save_store_files(game_files, &game, sizeof(game)) == (int32_t)sizeof(game) ? 0 : -1;
    }
    return save_store_files(SETTINGS_FILES, settings_get(), sizeof(current)) == (int32_t)sizeof(current) ? 0 : -1;
}

/* Dimmer when the battery is low: the backlight is 2 levels darker than the setting, but not below level 3; at level
 * 3 or darker it does not change. If the player changes the brightness while the battery is low, that value is used
 * as it is.
 * Only the actual backlight is affected; the level stored in the settings does not change. */
static int low_battery, user_choice;

int settings_set_low_battery(int low)
{
    if (low == low_battery) {
        return 0;
    }
    low_battery = low;
    user_choice = 0;
    return 1;
}

uint32_t settings_backlight_level(void)
{
    uint32_t b = settings_brightness_level() - 1u; /* counted from 0: 2 is level 3 */
    if (low_battery && !user_choice) {
        b = b > 4u ? b - 2u : b > 2u ? 2u : b;
    }
    return b + 1u;
}

void settings_apply_brightness(void)
{
    hal_backlight(settings_backlight_level() - 1u);
}

static const char *const filter_names[SETTINGS_FILTERS] = {"Sharp", "Scanlines", "LCD grid"};

uint32_t settings_filter(void)
{
    uint32_t f = own(SET_FILTER) ? game.filter : settings_get()->filter;
    return f < SETTINGS_FILTERS ? f : SETTINGS_FILTER_SHARP;
}

const char *settings_filter_name(void)
{
    return filter_names[settings_filter()];
}

void settings_step_filter(int32_t dir)
{
    int32_t f = (int32_t)settings_filter() + dir;
    uint8_t v = (uint8_t)(f < 0 ? 0 : f >= (int32_t)SETTINGS_FILTERS ? (int32_t)SETTINGS_FILTERS - 1 : f);
    if (game_files[0] != 0) {
        game.filter = v;
        game.set |= SET_FILTER;
    } else {
        settings_get()->filter = v;
    }
}

static const char *const graphics_names[SETTINGS_GRAPHICS] = {"Best", "Pixel"};

uint32_t settings_graphics(void)
{
    return own(SET_GRAPHICS) && game.graphics < SETTINGS_GRAPHICS ? game.graphics : SETTINGS_GRAPHICS_BEST;
}

const char *settings_graphics_name(void)
{
    return graphics_names[settings_graphics()];
}

void settings_step_graphics(int32_t dir)
{
    if (game_files[0] == 0) {
        return;
    }
    int32_t v = (int32_t)settings_graphics() + dir;
    game.graphics = (uint8_t)(v < 0 ? 0 : v >= (int32_t)SETTINGS_GRAPHICS ? (int32_t)SETTINGS_GRAPHICS - 1 : v);
    game.set |= SET_GRAPHICS;
}

int settings_language_fixed(void)
{
    return hal_device_info()->language != 0;
}

uint32_t settings_language(void)
{
    uint32_t l = hal_device_info()->language;
    if (l != 0) {
        return l - 1u < SETTINGS_LANGUAGES ? l - 1u : 0u;
    }
    l = settings_get()->language;
    return l < SETTINGS_LANGUAGES ? l : 0u;
}

void settings_step_language(int32_t dir)
{
    int32_t l = (int32_t)settings_language() + dir;
    settings_get()->language = (uint8_t)(l < 0 ? 0 : l >= (int32_t)SETTINGS_LANGUAGES ? (int32_t)SETTINGS_LANGUAGES - 1 : l);
}

/* Choices for auto sleep (minutes; 0 is never); the default is the 4th (5 minutes). Reason: it saves power when the
 * handheld is left alone, and 5 minutes is a common default for handhelds. */
static const uint8_t auto_sleep_min[SETTINGS_AUTO_SLEEP_CHOICES] = {0, 1, 3, 5, 10, 30};
static const char *const auto_sleep_names[SETTINGS_AUTO_SLEEP_CHOICES] = {"Off", "1 min", "3 min", "5 min", "10 min", "30 min"};
#define AUTO_SLEEP_DEFAULT 3u

static uint32_t auto_sleep_index(void)
{
    uint32_t v = settings_get()->auto_sleep;
    return v == 0u || v > SETTINGS_AUTO_SLEEP_CHOICES ? AUTO_SLEEP_DEFAULT : v - 1u;
}

uint32_t settings_auto_sleep_ms(void)
{
    return auto_sleep_min[auto_sleep_index()] * 60000u;
}

const char *settings_auto_sleep_name(void)
{
    return auto_sleep_names[auto_sleep_index()];
}

void settings_step_auto_sleep(int32_t dir)
{
    int32_t i = (int32_t)auto_sleep_index() + dir;
    i = i < 0 ? 0 : i >= (int32_t)SETTINGS_AUTO_SLEEP_CHOICES ? (int32_t)SETTINGS_AUTO_SLEEP_CHOICES - 1 : i;
    settings_get()->auto_sleep = (uint8_t)(i + 1);
}

int settings_rumble(void)
{
    uint8_t r = hal_device_info()->rumble;
    return r == 2u || (r == 1u && settings_get()->rumble_off == 0u);
}

void settings_set_rumble(int on)
{
    settings_get()->rumble_off = (uint8_t)(on ? 0u : 1u);
}

uint32_t settings_tv_output(void)
{
    uint32_t m = settings_get()->tv_output;
    return m < SETTINGS_TV_OUTPUTS ? m : 0u;
}

const char *settings_tv_output_name(void)
{
    static const char *const names[SETTINGS_TV_OUTPUTS] = {"1080p", "720p"};
    return names[settings_tv_output()];
}

void settings_step_tv_output(int32_t dir)
{
    int32_t m = (int32_t)settings_tv_output() + dir;
    settings_get()->tv_output = (uint8_t)(m < 0 ? 0 : m >= (int32_t)SETTINGS_TV_OUTPUTS ? SETTINGS_TV_OUTPUTS - 1u : (uint32_t)m);
}

int settings_tv_screen(void)
{
    return settings_get()->tv_screen != 0u;
}

void settings_set_tv_screen(int on)
{
    settings_get()->tv_screen = (uint8_t)(on != 0);
}

uint8_t settings_volume(void)
{
    return own(SET_VOLUME) ? game.volume : settings_get()->volume;
}

uint32_t settings_volume_level(void)
{
    return (settings_volume() * SETTINGS_VOLUME_LEVELS + 127u) / 255u;
}

void settings_set_volume_level(uint32_t level)
{
    level = level > SETTINGS_VOLUME_LEVELS ? SETTINGS_VOLUME_LEVELS : level;
    uint8_t v = (uint8_t)(level * 255u / SETTINGS_VOLUME_LEVELS);
    if (game_files[0] != 0) {
        game.volume = v;
        game.set |= SET_VOLUME;
    } else {
        settings_get()->volume = v;
    }
}

static uint32_t level_of(uint8_t stored, uint32_t def)
{
    return stored == 0 ? def : stored - 1u > SETTINGS_VOLUME_LEVELS ? SETTINGS_VOLUME_LEVELS : stored - 1u;
}

static uint8_t stored_level(uint32_t level)
{
    return (uint8_t)((level > SETTINGS_VOLUME_LEVELS ? SETTINGS_VOLUME_LEVELS : level) + 1u);
}

uint32_t settings_music_level(void)
{
    return own(SET_MUSIC) ? game.music : level_of(settings_get()->music, SETTINGS_MUSIC_DEFAULT);
}

void settings_set_music_level(uint32_t level)
{
    if (game_files[0] != 0) {
        game.music = (uint8_t)(level > SETTINGS_VOLUME_LEVELS ? SETTINGS_VOLUME_LEVELS : level);
        game.set |= SET_MUSIC;
    } else {
        settings_get()->music = stored_level(level);
    }
}

uint32_t settings_sfx_level(void)
{
    return own(SET_SFX) ? game.sfx : level_of(settings_get()->sfx, SETTINGS_SFX_DEFAULT);
}

void settings_set_sfx_level(uint32_t level)
{
    if (game_files[0] != 0) {
        game.sfx = (uint8_t)(level > SETTINGS_VOLUME_LEVELS ? SETTINGS_VOLUME_LEVELS : level);
        game.set |= SET_SFX;
    } else {
        settings_get()->sfx = stored_level(level);
    }
}

uint32_t settings_music_gain(void)
{
    return settings_music_level() * 256u / SETTINGS_VOLUME_LEVELS;
}

uint32_t settings_sfx_gain(void)
{
    return settings_sfx_level() * 256u / SETTINGS_VOLUME_LEVELS;
}

uint32_t settings_brightness_level(void)
{
    return (own(SET_BRIGHTNESS) ? game.brightness : settings_get()->brightness) + 1u;
}

void settings_set_brightness_level(uint32_t level)
{
    uint32_t n = hal_device_info()->backlight_levels;
    level = level < 1u ? 1u : level > n ? n : level;
    if (game_files[0] != 0) {
        game.brightness = (uint8_t)(level - 1u);
        game.set |= SET_BRIGHTNESS;
    } else {
        settings_get()->brightness = (uint8_t)(level - 1u);
    }
    user_choice = low_battery;
    settings_apply_brightness();
}
