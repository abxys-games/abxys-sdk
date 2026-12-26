/* 平台接口：可移植的上层（firmware/apps、firmware/services、firmware/runtime）只通过这里访问硬件，
 * 每个平台的移植层各实现一份（G&W 的在 platforms/gnw-zelda/port/）。
 * 设计见 docs/architecture.md 的“可移植运行时与平台接口”。 */
#ifndef GWGO_HAL_H
#define GWGO_HAL_H

#include <stdint.h>

#include "gw/gw_api.h"
/* 每个移植层一份的编译期参数：
 * HAL_BULK_BSS：大块系统数据（资源目录、音乐队列）的存放位置，写在变量定义前面；不需要特别安排的平台定义成空。
 * HAL_PROFILE：本机的架构档案（GW_PROFILE_*），加载器只加载这个档案的代码段。
 * HAL_STATIC_GAME：1 表示游戏与系统静态链接（Host Runtime），加载器不加载代码；0 表示从游戏包加载代码。
 * HAL_SCALED_SCREEN：1 表示屏幕可能比画面大，屏幕服务多留一块画面大小的缓冲用来放大；0 表示屏幕就是画面大小。
 * HAL_MENU_KEY_NAME：界面提示里打开系统菜单的那个键的名字（HAL_KEY_MENU），不定义时是 G&W 的 "GAME"。
 * HAL_WIFI：1 表示编进设置里的 Wi-Fi 页和屏幕键盘（apps/wifi.c、keyboard.c，有没有 Wi-Fi 在运行时问平台），不定义时是 0。
 * HAL_DRAW_PARTS：1 表示按画法和素材分开记绘制量（桌面的 gw test、gw run 报告最贵的几项用），不定义时是 0。
 * HAL_SPARE_BSS：不用清零的大块缓冲（开发机的输入录制）放哪儿，不定义时和普通变量一样；G&W 的 DTCM、AHB SRAM 都快满了。
 * HAL_AUDIO_LATENCY_MS：混进音频缓冲到从喇叭出声大约晚多少毫秒（输出缓冲平均的长度），不定义时是 0。
 *   music_position 减掉它，给的是听得到的位置。
 * HAL_ROLLBACK_MEMORY：联网对局回退重算放快照的内存有多少字节（apps/rollback.c），不定义时是 0：这个平台的对局按锁步打。 */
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

/* ---- 设备参数：来自设备描述文件（platforms/<平台>/profile.json） ---- */

typedef struct hal_device {
    uint16_t screen_width, screen_height; /* 帧缓冲的像素数 */
    uint8_t display_bpp;                  /* 帧缓冲每像素的字节数：2 是 RGB565，4 是 0x00RRGGBB */
    uint16_t modern_width;                /* 现代档的画面宽度（240–427，见 docs/sdk-and-abi.md 的“档位”）；0 表示不能运行现代档 */
    uint32_t buttons;                     /* 设备有哪些游戏按键（GW_BUTTON_* 位掩码） */
    uint32_t audio_rate;                  /* 音频输出的采样率 */
    uint8_t backlight_levels;             /* 背光档位数 */
    uint8_t backlight_default;            /* 默认档位，从 0 起 */
    uint8_t effects;                      /* 效果等级（GW_INFO_EFFECTS）：1 基础，2 增强 */
    uint8_t auto_sleep;                   /* 1 表示多久没按键就自动休眠、电源键让系统休眠（docs/launcher.md 的“系统设置”）；
                                           * 0 是交给别人管（libretro 核心里由 RetroArch 管） */
    uint8_t no_sleep;                     /* 1 表示没有手动休眠，设置里不显示 Sleep（libretro 核心：系统没给休眠的命令时） */
    uint8_t language;                     /* 平台给定的语言：0 是不给（设置里有 Language），1 + GW_LANG_* 是给定的
                                           * （libretro 核心跟 RetroArch 的，Host Runtime 的 --language） */
    uint8_t rumble;                       /* 震动马达（docs/launcher.md 的 Vibration）：0 没有，hal_rumble 什么都不做；1 有，
                                           * 设置里有 Vibration；2 交给别人（libretro 核心交给 RetroArch），设置里没有 */
    uint8_t tv_output;                    /* 1 表示能接电视（HDMI），设置里有 TV output（docs/launcher.md） */
    uint32_t draw_budget;                 /* 60 帧每秒时每帧的绘制预算（绘制量的单位见 sdk/src/core/gw_render.h） */
    uint8_t draw_costs;                   /* 记绘制量用哪套权重（GWR_COSTS_*，设备描述文件的 draw_costs） */
    uint8_t *game_area;                   /* 游戏区：放游戏的代码、数据、BSS 和堆；启动器运行时借它放游戏库 */
    uint32_t game_area_size;
    uint32_t game_stack_max;              /* 游戏栈的上限 */
    const char *id;                       /* 设备描述的 id（gw_api.h 的 sys->device），例如 "rg34xx" */
    const char *host;                     /* gwgo 运行在别的系统里时是那个系统的名字（libretro 核心：启动脚本给的，例如
                                           * "muOS"），设置里多一项 Back to <名字>；NULL 是自己的系统 */
    const char *handheld, *host_version;  /* 运行在别的系统里时，那个系统写的型号和它的版本（启动脚本给的）；NULL 是没有 */
    uint8_t card_games;                   /* 1 表示从电脑拷进卡的、没签名的游戏能直接运行（G&W）；有沙箱的也接受，写进 /system/handheld.json */
    uint8_t stock_system;                 /* 1 表示同一台机器上还有原厂系统（G&W 双系统），设置里多一项 Original system，
                                           * 确认后调 hal_exit 重启进原厂系统 */
} hal_device;

const hal_device *hal_device_info(void);
/* 实际生效的 CPU 主频（系统信息页显示）。 */
uint32_t hal_cpu_hz(void);

/* ---- 显示 ---- */

/* 帧缓冲（screen_width × screen_height 个像素，格式见 display_bpp）：i 是 0、1 时总有；有第三块的平台 i 为 2 时给它，
 * 屏幕服务就三块轮转（RG34XX：电视和屏幕刷新不同步，见 docs/target-rg34xx.md 的“电视”），没有时返回 NULL。 */
void *hal_display_buffer(uint32_t i);
/* 打开屏幕并显示 fb；休眠唤醒后再调用一次。返回 0 表示成功，否则是失败步骤的编号。 */
int hal_display_on(const void *fb);
/* 下一次垂直消隐时切换到 fb，并等到切换完成（最多约一帧）。 */
void hal_display_show(const void *fb);
/* 等屏幕刷新的空档：hal_display_show 等刷新时，只要离刷新还够做一件小事（G&W 上 6ms），就反复调用 fn，fn 返回 0 表示
 * 没事可做了。用来补读音乐流，不占游戏的帧。不支持的平台什么也不做（上层另有兜底）。传 NULL 取消。 */
void hal_display_idle(int (*fn)(void));
/* 背光档位，0 到 backlight_levels - 1。 */
void hal_backlight(uint32_t level);
/* 震动：游戏运行时每帧调用一次，给这一帧马达的强度 0–255（0 是停，已乘过设置）。只能开、关的马达由平台按强度
 * 疏密地开关（RG34XX）。没有马达（hal_device.rumble 为 0）的平台什么都不做。休眠、重启和关机时平台自己把马达停掉。 */
void hal_rumble(uint32_t strength);
/* 接电视时的设置（hal_device.tv_output 为 1 的设备，docs/launcher.md 的 TV output、Handheld screen）：mode 0 是 1080p、1 是 720p，
 * 都铺满高度；screen_on 为 0 时接着电视关掉掌机屏幕的背光。开机读完设置和改设置时调用；
 * 插拔电视、切换输出由平台自己管。没有电视输出的平台什么都不做。 */
void hal_tv_output(uint32_t mode, int screen_on);
/* 屏幕尺寸要换了（只在启动时定尺寸的平台：RG34XX 只接电视时是 16:9，docs/target-rg34xx.md 的“电视”）：
 * HAL_DISPLAY_RESTART 是界面上（不在游戏里）重启回主菜单换尺寸，游戏里等退出；HAL_DISPLAY_GONE 是现在的画面已经看不见了
 * （拔掉了电视），游戏里也像退出游戏一样存档、回主菜单。其余平台返回 0。 */
enum { HAL_DISPLAY_RESTART = 1, HAL_DISPLAY_GONE = 2 };
uint32_t hal_display_stale(void);

/* ---- 按键 ---- */

/* 低 16 位是游戏按键，取值与 GW_BUTTON_* 相同；系统键在高位，游戏读不到。 */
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
    HAL_KEY_MENU = 1u << 16,  /* 打开系统菜单（G&W 的 GAME） */
    HAL_KEY_POWER = 1u << 17,
    HAL_KEY_VOL_UP = 1u << 18,   /* 音量键（RG34XX）：调系统的音量并弹出音量提示，不交给游戏；没有音量键的设备不报 */
    HAL_KEY_VOL_DOWN = 1u << 19,
};
#define HAL_KEY_GAME_MASK 0xFFFFu

/* 当前按下的键的位掩码。 */
uint32_t hal_keys(void);

/* ---- 时间 ---- */

/* 开机以来的毫秒数（G&W 上每 10ms 走一次）。 */
uint32_t hal_millis(void);
void hal_delay_ms(uint32_t ms);
/* 今天（UTC）是 1970-01-01 起的第几天，给每日一局（docs/records.md 的“模式”）；没有可信的时钟时返回 0：
 * G&W 上总是 0，Linux 掌机的时钟早于 2026 年（还没对过）时也是 0。 */
uint32_t hal_utc_day(void);
#define HAL_DAY_SANE 20454u /* 2026-01-01：早于它的时钟没对过 */
/* 高精度计数器（G&W 上是 CPU 周期数），只用于调试计时和随机种子。 */
uint32_t hal_cycles(void);
/* 单调的微秒数（会回绕，只用来算一小段时间的差），量每帧的耗时用。 */
uint32_t hal_micros(void);
/* ms 毫秒后调用一次 fn，给游戏的限时操作兜底；fn 为 NULL 时取消。
 * fn 在平台的回调里运行（G&W 上是中断），这时不能用文件接口。 */
void hal_deadline(uint32_t ms, void (*fn)(void));
/* 正在 hal_deadline 的回调里运行时返回 1。 */
int hal_in_callback(void);

/* ---- 音频输出 ---- */

/* 填写 n 个采样（16 位单声道）的回调，在平台的音频回调里运行（G&W 上是 DMA 中断）。 */
typedef void (*hal_audio_fill_fn)(int16_t *dst, uint32_t n);

/* 按 rate_hz 开始播放，之后不断调用 fill 取采样。返回 0 表示成功，-1 表示不支持这个采样率。 */
int hal_audio_start(uint32_t rate_hz, hal_audio_fill_fn fill);
void hal_audio_stop(void);
/* 与音频回调互斥的临界区（G&W 上是关中断），只包住几条赋值。 */
void hal_audio_lock(void);
void hal_audio_unlock(void);

/* ---- 文件 ---- */

/* 路径以 '/' 开头，根目录是存储卡。返回值：0 表示成功，否则是下面的错误码。 */
enum {
    HAL_ERR_NOT_FOUND = -1, /* 文件或目录不存在 */
    HAL_ERR_EXIST = -2,     /* 已经存在 */
    HAL_ERR_IO = -3,        /* 其他错误 */
};

typedef enum {
    HAL_OPEN_READ = 0, /* 只读，文件必须存在 */
    HAL_OPEN_CREATE,   /* 写：新建，已存在时清空 */
    HAL_OPEN_NEW,      /* 写：新建，已存在时失败（HAL_ERR_EXIST） */
    HAL_OPEN_UPDATE,   /* 写：打开，不存在时新建，内容保留 */
    HAL_OPEN_APPEND,   /* 写：同 HAL_OPEN_UPDATE，位置在末尾 */
} hal_open_mode;

/* 文件和目录对象由调用者分配，内容归移植层：大小够放各平台的对象（G&W 上是 FatFs 的 FIL 和 DIR）。 */
typedef struct hal_file {
    uint64_t opaque[75];
} hal_file;
typedef struct hal_dir {
    uint64_t opaque[10];
} hal_dir;

typedef struct hal_dirent {
    char name[256];  /* 读到末尾时 name[0] 是 '\0' */
    uint32_t size;
    uint32_t mtime;  /* 修改时间，编码由平台决定，只用来判断文件有没有变 */
    uint8_t is_dir;
} hal_dirent;

/* 挂载存储卡。返回 0 表示成功，否则是平台的错误码（写进日志用）。 */
int hal_fs_mount(void);
/* 卸载（休眠和关机前调用）：卡上的写入做完。返回之前是否已挂载。之后再 hal_fs_mount 挂上同一张卡时，卸载前打开的
 * 文件照常能读写（游戏包、音乐流、录像在休眠前后一直开着）。 */
int hal_fs_unmount(void);
/* 文件系统类型的名字（"FAT32"、"exFAT" 等），没有挂载时返回 "none"。 */
const char *hal_fs_type(void);
/* 剩余和总容量，单位 MB。 */
int hal_fs_usage(uint32_t *free_mb, uint32_t *total_mb);

int hal_file_open(hal_file *f, const char *path, hal_open_mode mode);
int hal_file_close(hal_file *f);
/* *done 是实际读写的字节数；读到文件末尾不算错误。 */
int hal_file_read(hal_file *f, void *buf, uint32_t len, uint32_t *done);
int hal_file_write(hal_file *f, const void *buf, uint32_t len, uint32_t *done);
int hal_file_seek(hal_file *f, uint32_t offset);
uint32_t hal_file_tell(hal_file *f);
uint32_t hal_file_size(hal_file *f);
/* 写到卡上才返回，掉电也不丢。真机上可能要一百多毫秒，游戏运行时不用。 */
int hal_file_sync(hal_file *f);
/* 交给系统就返回，不等写到卡上：程序崩溃不丢，掉电可能丢最近几十秒的。没有系统替它写的平台（G&W）和 hal_file_sync 一样。 */
int hal_file_flush(hal_file *f);

int hal_dir_open(hal_dir *d, const char *path);
int hal_dir_read(hal_dir *d, hal_dirent *out);
int hal_dir_close(hal_dir *d);

int hal_mkdir(const char *path);
int hal_remove(const char *path);
int hal_rename(const char *from, const char *to);

/* ---- 重启和启动参数 ---- */

#define HAL_BOOT_ARGS_MAX 240u

/* 带着启动参数重启系统（G&W 上是软复位），不返回。len 不超过 HAL_BOOT_ARGS_MAX。 */
__attribute__((noreturn)) void hal_restart(const void *args, uint32_t len);
/* 取出并清除启动参数，最多写 size 字节，返回参数的长度；没有时返回 0。 */
uint32_t hal_boot_args_take(void *out, uint32_t size);

/* ---- 崩溃现场 ---- */

/* 记下正在运行的游戏（调用入口之前设置），崩溃报告用它把 PC 换算成游戏内的偏移。 */
void hal_crash_set_game(const char *id, uintptr_t base, uint32_t size);
void hal_crash_clear_game(void);
#define HAL_CRASH_TEXT_MAX 1024u
/* 上一次运行留下崩溃现场时，把报告正文写进 text（至少 HAL_CRASH_TEXT_MAX 字节）并清除现场，返回正文的长度；没有时返回 0。 */
uint32_t hal_crash_take(char *text);

/* ---- 栈的用量 ---- */

/* 从当前的栈指针往下到栈底填上图案（游戏启动前调用）。之后 hal_stack_peak 返回从这里往下最深用到了多少字节，
 * 包括游戏和它调用的系统函数。不支持的平台（桌面）什么都不做，hal_stack_peak 返回 0。 */
void hal_stack_mark(void);
uint32_t hal_stack_peak(void);

/* ---- 游戏代码 ---- */

/* 代码和数据写进 [addr, addr + len) 之后、执行之前调用（G&W 上刷新缓存）。开头的 text 字节是指令：在沙箱里它们从此
 * 只读、可执行，别的内存不能再变成可执行。0 是成功。 */
int hal_code_ready(void *addr, uint32_t len, uint32_t text);

/* ---- 沙箱（docs/sandbox.md）：Linux 掌机端。没有沙箱的平台 hal_sandbox_supported 返回 0，别的几个不会被调用。 ---- */

int hal_sandbox_supported(void);
/* 在一个用完就丢的进程里调用 fn，拿回它的返回值和写进 reason 的话。原因：fn 会读账号令牌，不能留在后来装游戏的内存里。 */
int hal_sandbox_judge(int (*fn)(const char *path, char *reason, uint32_t cap), const char *path, char *reason, uint32_t cap);
/* 分成两个进程，在开音频等线程之前调用。在沙箱里的那个返回 0；失败返回负数，这款游戏就不能运行。 */
int hal_sandbox_start(const char *path, const char *id);
/* 屏幕和声音都打开之后、读入游戏的代码之前调用：从这里起只能读写已经打开的文件。0 是锁好了。 */
int hal_sandbox_lock(void);
int hal_sandbox_active(void); /* 这个进程在沙箱里 */
uint32_t hal_sandbox_seconds(void); /* 沙箱里：外面的进程的钟走到这次打开以来第几秒（休眠、待机不算） */

/* ---- 电源 ---- */

typedef enum {
    HAL_CHARGE_DISCHARGING = 0, /* 用电池 */
    HAL_CHARGE_CHARGING,
    HAL_CHARGE_FULL,
    HAL_CHARGE_NO_BATTERY,
} hal_charge;

typedef struct hal_battery {
    int32_t raw;      /* 平台的原始采样值，采样失败时为 -1 */
    uint32_t percent; /* 0–100 */
    hal_charge charge;
} hal_battery;

void hal_battery_read(hal_battery *out);
/* 休眠到用户按电源键。调用前先停音频、卸载存储卡；返回后屏幕、存储卡和音频都要重新打开。 */
void hal_sleep(void);
/* 联网待机（docs/launcher.md 的“系统设置”的 Auto sleep）：on 为 1 时关掉背光、CPU 降到最低频，网络保持连着；
 * 为 0 时恢复（背光由调用者按设置重新点亮）。没有远程调试的平台什么都不做。 */
void hal_standby(int on);
/* 远程使用的租约（docs/target-rg34xx.md 的“AI Agent 怎么操作设备”）：AI Agent 经隧道用设备时持有它，期间不自动休眠、
 * 不待机（电源键照常）。返回 1 表示现在有没到期的租约。没有远程调试的平台返回 0。 */
int hal_remote_awake(void);
/* 待机时平台自己的唤醒原因：返回 1 就结束待机（RG34XX：插上或拔掉电视）。没有的平台返回 0。 */
int hal_standby_wake(void);
/* 关机，按电源键从头启动。调用前先停音频、卸载存储卡。 */
__attribute__((noreturn)) void hal_power_off(void);
/* 退出 gwgo，回到运行它的系统（hal_device.host 不是 NULL 的平台；libretro 核心请 RetroArch 关闭内容），或者重启进
 * 原厂系统（hal_device.stock_system 为 1 的平台）。其余平台不会调用，照关机处理。 */
__attribute__((noreturn)) void hal_exit(void);

#endif
