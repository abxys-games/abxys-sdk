/* 游戏加载器（游戏与系统静态链接的平台，即 hal_port.h 里 HAL_STATIC_GAME 为 1 时，只检查文件头和找出资源段）：
 * 从 TF 卡读 .gwp，先校验文件头、ABI 版本、架构档案、画面参数和内存需求，全部通过后
 * 才把本机架构档案（hal_port.h 的 HAL_PROFILE）的代码段读进游戏区，校验 CRC、按重定位表给每个地址字
 * （armv7em-dp 是 32 位，aarch64 是 64 位）加上加载基址、清零 BSS、调用 .init_array。
 * 格式见 sdk/include/gw/gwp.h，步骤见 docs/architecture.md 的“原生游戏运行时”。 */
#ifndef GWGO_LOADER_H
#define GWGO_LOADER_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw/gwp.h"

enum {
    LOAD_OK = 0,
    LOAD_ERR_OPEN,    /* 打不开文件 */
    LOAD_ERR_HEADER,  /* 不是游戏包，或文件头损坏 */
    LOAD_ERR_ABI,     /* 包格式或 ABI 版本比系统新，或主版本不同 */
    LOAD_ERR_PROFILE, /* 没有本机架构档案的代码 */
    LOAD_ERR_SCREEN,  /* 档位、分辨率或帧率不支持（G&W 不能运行现代档） */
    LOAD_ERR_MEMORY,  /* 代码、数据、BSS 和堆放不进游戏区，或栈超过上限 */
    LOAD_ERR_DAMAGED, /* 段越界、CRC 不对、重定位越界 */
    LOAD_ERR_READ,    /* 读卡出错 */
    LOAD_ERR_POLICY,  /* 可选模块的检查不让运行，例如开发者模式关着时没有平台签名 */
};

/* 加载前的检查（可选功能模块提供，例如商店模块：开发者模式关着时只运行带平台签名的包）。文件头通过之后、
 * 读代码之前调用；返回 0 允许，LOADER_SANDBOX 是只能在沙箱里运行，LOADER_SANDBOX_OWN 是玩家自己拷进卡的、没签名的包：
 * 也在沙箱里，存档和设置另放一份（services/save.h 的 save_own_copy）；LOADER_SANDBOX_TRIAL 加上秒数是付费游戏的试玩，
 * 也在沙箱里，这么多秒之后退出（docs/paid-games.md）；负数是不允许，原因写进 reason。
 * 默认都允许（loader.c 里的弱定义），G&W 的固件就是这样。 */
#define LOADER_SANDBOX 1
#define LOADER_SANDBOX_OWN 2
#define LOADER_SANDBOX_TRIAL 1000
int loader_policy(const char *path, char *reason, uint32_t cap);

typedef struct loaded_game {
    gwp_header header;
    uintptr_t base;         /* 加载基址 */
    uint32_t image_size;    /* 代码和数据 */
    uint32_t bss_size;
    uint32_t relocs;
    uintptr_t heap_start;   /* BSS 之后，8 字节对齐 */
    uintptr_t heap_end;
    uint32_t tier;          /* 按哪个档位运行（GW_TIER_*）：兼容 G&W 的现代档游戏在没有现代档的设备上按经典档 */
    uint32_t assets_offset; /* 这个档位的资源段在文件中的位置；没有资源段时两项都是 0 */
    uint32_t assets_size;
    gw_main_fn entry;
    gwp_screens screens;    /* 游戏做了哪几层画面（没有画面段时全是 0：只有像素一层） */
    uint32_t records_offset; /* 纪录段在文件中的位置（runtime/records.c 读）；没有时两项都是 0 */
    uint32_t records_size;
    char reason[80];        /* 失败时给人看的原因，一行英文 */
} loaded_game;

/* 把 path 加载到游戏区 [base, limit)，栈上限取设备参数的 game_stack_max。返回 LOAD_OK 或 LOAD_ERR_*，
 * 失败时 out->reason 写明原因。LOAD_ERR_MEMORY 及之前的检查都只读文件头和段目录，不改动游戏区。 */
int loader_load(const char *path, uintptr_t base, uintptr_t limit, loaded_game *out);
/* 启动游戏的第一步，在开音频等线程之前调用：问 loader_policy，只能在沙箱里运行的分出沙箱的进程（hal_sandbox_start），
 * 之后的步骤都在那里面。不该运行的这里不管，loader_load 会拒绝并给出原因。 */
void loader_enter_sandbox(const char *path);
/* loader_load 之后：这一次还能试玩几秒，不是试玩时是 0。 */
uint32_t loader_trial_left(void);
/* 试玩的时间由沙箱外面的进程按自己的钟记（seconds 从这次打开算起）；电脑上的 gw launcher 没有沙箱，游戏进程自己记。
 * 先记后玩：打开时就在卡上记好接下来的 LOADER_TRIAL_AHEAD_S 秒，快用完时再往前记。原因：断电、被外面的程序结束时
 * 来不及记，只能多算，不能少算。loader_trial_tick 大约每秒调用一次；返回 1：时间到了还不退出，或者卡写不了、
 * 记好的用完了，该结束它。loader_trial_end 在结束时调用，改成真的用了多久。
 * 记到卡上的是 loader_trial_played（商店模块提供，默认什么也不做）；没记上时返回 -1。 */
#define LOADER_TRIAL_AHEAD_S 30u
#define LOADER_TRIAL_RETRY_S 5u  /* 提前这么久往前记：一次写不成还有几次机会 */
#define LOADER_TRIAL_GRACE_S 30u /* 到时间以后，留给游戏存档、退出的 */
int loader_trial_tick(uint32_t seconds);
void loader_trial_end(uint32_t seconds);
int loader_trial_played(const char *id, uint32_t seconds);
/* 错误码的简短名字。 */
const char *loader_error(int err);

#endif
