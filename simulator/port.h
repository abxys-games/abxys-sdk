/* Host Runtime 的移植层（port.c）给入口程序用的接口：host.c 运行单个游戏，launcher.c 运行启动器；
 * libretro 核心（platforms/libretro/core.c）的子进程也用它。 */
#ifndef GW_HOST_PORT_H
#define GW_HOST_PORT_H

#include <stdint.h>

#define PORT_SCRIPT_MAX 64u

/* 跨“重启”保留的状态。launcher.c 把它放在父子进程共享的内存里；host.c 不重启，用普通的静态变量。 */
typedef struct port_shared {
    uint64_t clock_us;               /* 虚拟时钟：只在 hal_delay_ms 和 hal_display_show 里前进 */
    uint32_t script[PORT_SCRIPT_MAX]; /* 待按的键，一个一个按 */
    uint32_t script_len;
    uint64_t script_start;           /* 第一个键开始的时刻 */
    uint32_t hold_key;               /* hold 动作：从 hold_from 到 hold_until 一直按着的键 */
    uint64_t hold_from, hold_until;
    uint32_t boot_len;               /* 启动参数；0 表示没有 */
    uint8_t boot_args[240];
    uint8_t plugged;                 /* 脚本里插上了电源（plug、unplug）：有 --battery 时报充电中 */
    uint8_t battery;                 /* 脚本改的电量（battery:N）加 1；0 表示没改 */
    uint8_t rumble;                  /* 这一帧马达的强度（hal_rumble）：libretro 核心的外壳读它，交给 RetroArch */
} port_shared;

/* 设备参数的命令行选项（来自设备描述文件，由 gw 传入；不给时是 gnw-zelda 的值）：
 *   --screen 宽x高      屏幕的像素数
 *   --width 宽          现代档的画面宽度（240–427）；不给时设备不能运行现代档
 *   --buttons 掩码      设备有哪些游戏按键（GW_BUTTON_* 位掩码，十六进制）
 *   --game-ram 字节数   游戏区的大小（启动器借它放游戏库和封面缓存）
 *   --today 天数        每日一局的日期（hal_utc_day：1970-01-01 起的天数，0 是不知道）；不给时看电脑的时钟
 *   --rumble on|pass    有震动马达：on 是设置里有 Vibration（预览 RG34XX），pass 是交给别人（libretro 核心交给 RetroArch）；
 *                       不给时没有马达
 * 是这些选项时记下来并返回 1，否则返回 0。要在 port_init 之前调用。 */
int port_option(const char *name, const char *value);

/* 开始使用移植层。card 是存储卡的根目录（文件接口的路径都在它下面），为 NULL 时路径原样使用，
 * 只有 "@saves" 换成 save_dir；frame_prefix 非 0 时日志每行前面加 "[frame N] "；
 * clock_audio 非 0 时随虚拟时钟取走声音（相当于设备的音频中断，启动器用），为 0 时由调用者用 port_audio 取。 */
void port_init(port_shared *shared, const char *card, const char *save_dir, int frame_prefix, int clock_audio);
/* clock_audio 时把取走的声音（22050Hz 单声道 16 位，本机字节序）写进 fd（gw launcher --audio）。 */
void port_audio_out(int fd);
/* 下一次存档写到这个百分比时“断电”：进程以退出码 75 结束。 */
void port_powercut(int percent);
/* 取 n 个音频采样（音频没有开始时是静音）。 */
void port_audio(int16_t *out, uint32_t n);
/* 接着按这些键（HAL_KEY_* 位掩码）：每个键先松开 60ms 再按住 60ms。 */
void port_press(const uint32_t *keys, uint32_t n);
/* 排好的键按完以后按住 keys 这么久（虚拟时间），再松开。 */
void port_hold(uint32_t keys, uint64_t us);
/* 排好的键都按完了。 */
int port_keys_done(void);
/* 按键改由 fn 给出（libretro 核心：RetroArch 每帧读到的键），不再用脚本。 */
void port_keys_from(uint32_t (*fn)(void));
/* 有存储卡目录时，路径以 prefix + "/" 开头的文件改到 dir 下（libretro 核心把内容所在的目录挂在 "/content"，核心所在的目录挂在 "/core"）；最多两处。 */
void port_mount(const char *prefix, const char *dir);
/* 正在显示的帧缓冲（最近一次 hal_display_show 的参数）：屏幕的像素数个 0x00RRGGBB。 */
const uint32_t *port_shown(void);
/* 显示过几次帧缓冲（hal_display_show、hal_display_on 各算一次）：没变说明画面和上次看时一样（libretro 核心据此交重复帧）。 */
uint32_t port_show_count(void);
/* 虚拟时钟每次前进之后调用 fn（launcher.c 用它发现界面已经空闲）。 */
void port_on_tick(void (*fn)(void));
/* 重启、关机和回到别的系统时调用 fn（不返回）：kind 是 PORT_RESTART、PORT_POWER_OFF 或 PORT_EXIT。 */
enum { PORT_RESTART = 80, PORT_POWER_OFF = 81, PORT_EXIT = 82 };
void port_on_exit(void (*fn)(int kind));

#endif
