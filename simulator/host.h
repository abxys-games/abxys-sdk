/* Host Runtime：在桌面上运行游戏。和游戏、SDK 静态链接成一个本机程序（由 gw 编译），
 * gw_api 的实现与设备是同一份（firmware/runtime/api.c），所以截图和真机逐像素一致。 */
#ifndef GW_HOST_H
#define GW_HOST_H

#include <stdint.h>
#include <stdio.h>

#include "gw/gw_api.h"

typedef struct host_config {
    const char *assets;   /* 资源文件（GWAS），可以为 NULL */
    const char *save_dir; /* 存档目录 */
    uint32_t seed;        /* 随机数种子 */
    uint32_t heap;        /* 游戏堆预算（字节） */
    uint32_t fps;         /* 30 或 60 */
    uint32_t tier;        /* GW_TIER_*；现代档要求设备给出画面宽度（port.c 的 --width） */
    uint32_t screen_mode; /* 画面模式（GW_SCREEN_*，gw 按游戏声明的和设备支持的算好），设备不支持时退回低一层 */
    uint32_t ratios;      /* 游戏做了哪几档原生（GWP_SCREENS_4_3 等的位），screen_game 在里面选一档 */
    const char *records;  /* 纪录段（gwp.h 的 gwp_records，gw 从 game.json 生成），没有声明时为 NULL */
    const gw_match *match; /* 按对局运行（gw test 的 match、gw run --match），单机时为 NULL */
    int online;            /* 窗口模式的联网对局（gw run --online）：帧由 gw 经标准输入给，见 sdl.c */
} host_config;

/* 加载资源，准备好函数表，但不发 INIT。失败时返回非 0。单元测试只调用这一步。 */
int host_setup(const host_config *cfg);
/* host_setup 准备好的函数表。 */
const gw_api *host_api(void);
/* host_setup，然后向游戏发送 INIT。失败时返回非 0。 */
int host_init(const host_config *cfg);
/* 运行一帧：读入按键，UPDATE，RENDER，然后让本帧的音频命令生效。游戏请求退出后返回 1。 */
int host_frame(uint32_t buttons);
/* 对局：按席位给按键运行一帧（runtime/api.h 的 api_frame_seats，带 API_SEAT_LEFT 的席位离开）。 */
int host_frame_seats(const uint16_t *seats);
/* 对局的状态哈希链（gw_match_check）和游戏报的结果（报了才返回 1）。 */
uint32_t host_match_check(uint32_t *count);
int host_match_result(gw_match_result *out);
/* 联网对局（--online）：状态哈希变了时写一行 "c <次数> <哈希链>"，游戏报了结果后写 "r <结果的十六进制>"，然后 fflush。 */
void host_online_report(FILE *out, uint32_t *last_count);
/* 和设备退出游戏一样，先发 EXIT_REQUESTED 再发 SHUTDOWN。 */
void host_shutdown(void);
uint32_t host_frames(void);
/* 屏幕的像素数（设备描述文件给出，默认 320×240）和屏幕上的画面：屏幕比游戏画面大时，游戏画面整数放大后居中。 */
uint32_t host_width(void);
uint32_t host_height(void);
const uint32_t *host_framebuffer(void); /* 0x00RRGGBB */
/* 取刚运行的那一帧的音频采样（22050Hz 单声道，一帧 22050 / fps 个）；n 更大时后面补静音。 */
void host_audio(int16_t *out, uint32_t n);
/* 把屏幕上的画面写到文件：每像素一个小端的 0x00RRGGBB（ffmpeg 的 bgr0）。 */
int host_write_frame(const char *path);

/* 窗口模式（simulator/sdl.c，只在编译时定义了 GW_HOST_SDL 才有）。
 * max_frames 为 0 表示一直运行到关闭窗口；shot_frame 非 0 时在运行完这么多帧后截图到 shot_path。 */
int host_window_main(const host_config *cfg, uint32_t max_frames, uint32_t shot_frame, const char *shot_path);

#endif
