/* 系统设置：存在 TF 卡的 /system/settings.a 和 settings.b，A/B 两份，格式与存档相同（sdk/src/core/gw_save.c）。 */
#ifndef GWGO_SETTINGS_H
#define GWGO_SETTINGS_H

#include <stdint.h>

#define SETTINGS_VERSION 1u

typedef struct settings {
    uint32_t version;   /* SETTINGS_VERSION；读到别的版本时用默认值 */
    uint8_t volume;     /* 主音量 0–255 */
    uint8_t brightness; /* 背光档位，0 .. hal_device_info()->backlight_levels - 1 */
    uint8_t auto_sleep; /* 自动休眠：0 是默认（5 分钟），1..SETTINGS_AUTO_SLEEP_CHOICES 是 Off、1、3、5、10、30 分钟 */
    uint8_t music;      /* 音乐音量：0 是默认（第 6 档），1..11 是 0–10 档 */
    uint8_t sfx;        /* 音效音量：0 是默认（第 10 档），1..11 是 0–10 档 */
    uint8_t filter;     /* 放大滤镜：SETTINGS_FILTER_*，0 是清晰 */
    uint8_t language;   /* 游戏显示的语言：GW_LANG_*，0 是英文；只有系统级 */
    uint8_t rumble_off; /* 震动：0 是开（默认），1 是关；只有系统级 */
    uint8_t tv_output;  /* 接电视时的画面：hal_tv_output 的取值，0 是 1080p 铺满高度（默认）；只有系统级 */
    uint8_t tv_screen;  /* 接电视时掌机屏幕：0 是关（默认），1 是开；只有系统级 */
    uint8_t reserved[2];
} settings;

/* 两层设置（docs/launcher.md 的“两层设置”）：settings 是系统级，启动器的设置里调的就是它，是启动器和所有游戏的默认值。
 * 运行一款游戏时调用 settings_enter_game，之后音量、音乐、音效、亮度和放大滤镜先看这款游戏自己的（游戏里的系统菜单和音量键
 * 调的就是它，按游戏存在 /system/games/<id>.a、.b），没调过的项跟着系统级；settings_save 只写这款游戏的那份。
 * 下面的档位函数都按这个规则取值、改值；自动休眠只有系统级。 */
void settings_enter_game(const char *id);
/* 在游戏里（调过 settings_enter_game）时返回 1。 */
int settings_in_game(void);
/* 当前的音量 0–255（游戏里先看游戏级）。 */
uint8_t settings_volume(void);

/* 从 TF 卡读设置（需要已挂载）；没有或无效时用默认值。返回 1 表示从卡上读到，0 表示用了默认值。 */
int settings_load(void);
/* 当前设置，可以直接修改，改完调用 settings_save。 */
settings *settings_get(void);
/* 写回 TF 卡，成功返回 0。 */
int settings_save(void);
/* 按当前设置设背光（点亮屏幕和唤醒后调用）。 */
void settings_apply_brightness(void);
/* 电量低（用电池、不到 20%）时实际的背光比设置暗 1–2 档，见 settings_backlight_level。电源服务定期告诉它电量低不低；
 * 状态变了返回 1，由调用者重设背光。 */
int settings_set_low_battery(int low);
/* 实际的背光档位（从 1 数）：平时就是设置的档位；电量低时第 5 档以上暗 2 档，第 4 档暗到第 3 档，第 3 档以下不变；
 * 电量低期间自己调过亮度就照调的。 */
uint32_t settings_backlight_level(void);

/* 界面上的档位：音量 0–10 档（0 静音），亮度 1–10 档。设亮度时立即生效。 */
#define SETTINGS_VOLUME_LEVELS 10u
uint32_t settings_volume_level(void);
void settings_set_volume_level(uint32_t level);
uint32_t settings_brightness_level(void);
void settings_set_brightness_level(uint32_t level);
/* 音乐和音效各自的音量：0–10 档（0 静音），默认音乐第 6 档、音效第 10 档，音效比背景音乐响，不喧宾夺主。
 * 它们在主音量之前乘上去（混音器的 gwm_set_gains）：*_gain 是 0..256。 */
#define SETTINGS_MUSIC_DEFAULT   6u
#define SETTINGS_SFX_DEFAULT 10u
uint32_t settings_music_level(void);
void settings_set_music_level(uint32_t level);
uint32_t settings_sfx_level(void);
void settings_set_sfx_level(uint32_t level);
uint32_t settings_music_gain(void);
uint32_t settings_sfx_gain(void);

/* 放大滤镜（docs/launcher.md 的“放大滤镜”）：经典档游戏放大显示时的效果，默认清晰；左右键换一档（dir 为 ±1），
 * 到头不再变。 */
enum { SETTINGS_FILTER_SHARP, SETTINGS_FILTER_SCANLINES, SETTINGS_FILTER_LCD, SETTINGS_FILTERS };
uint32_t settings_filter(void);
const char *settings_filter_name(void);
void settings_step_filter(int32_t dir);

/* 画面（docs/launcher.md 的“系统菜单”）：只有游戏级。Best 是这款游戏在这台设备上能用的最高一层（gw_api.h 的
 * “画面模式”），默认；Pixel 是一般的像素画面。左右键换一档，到头不再变；在启动器里不变。 */
enum { SETTINGS_GRAPHICS_BEST, SETTINGS_GRAPHICS_PIXEL, SETTINGS_GRAPHICS };
uint32_t settings_graphics(void);
const char *settings_graphics_name(void);
void settings_step_graphics(int32_t dir);

/* 语言（docs/launcher.md 的 Language）：游戏用 gw_language() 读到它（GW_LANG_*），只有系统级，默认英文；左右键换一种，
 * 到头不再变。平台给定语言时（hal_device.language：libretro 核心跟 RetroArch，Host Runtime 的 --language）用给定的，
 * 设置里没有这一项。 */
#define SETTINGS_LANGUAGES 2u
uint32_t settings_language(void);
void settings_step_language(int32_t dir);
/* 平台给定了语言时返回 1。 */
int settings_language_fixed(void);

/* 震动（docs/launcher.md 的 Vibration）：只有系统级，默认开。settings_rumble 是游戏的震动这时能不能传到马达：
 * 设备没有马达时是 0，交给别人（hal_device.rumble 为 2）时总是 1。 */
int settings_rumble(void);
void settings_set_rumble(int on);

/* 接电视时的画面（docs/launcher.md 的 TV output）：只有系统级；取值见 hal_tv_output，界面上的文字（"1080p"），
 * 左右键换一档（dir 为 ±1，到头不绕回）。 */
#define SETTINGS_TV_OUTPUTS 2u
uint32_t settings_tv_output(void);
const char *settings_tv_output_name(void);
void settings_step_tv_output(int32_t dir);
/* 接电视时掌机屏幕亮不亮（docs/launcher.md 的 Handheld screen）：只有系统级，默认关。 */
int settings_tv_screen(void);
void settings_set_tv_screen(int on);

/* 自动休眠：多久没按键就休眠（毫秒，0 是不自动休眠）、界面上的文字（"5 min"、"Off"），左右键换一档（dir 为 ±1）。 */
#define SETTINGS_AUTO_SLEEP_CHOICES 6u
uint32_t settings_auto_sleep_ms(void);
const char *settings_auto_sleep_name(void);
void settings_step_auto_sleep(int32_t dir);

#endif
