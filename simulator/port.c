/* Host Runtime 的移植层：平台接口（hal/hal.h）在桌面上的实现，加上用系统 malloc 的游戏堆。
 * 时间是虚拟的（只在延时和显示一帧时前进），按键来自脚本，所以运行结果是确定的。 */
#define _DEFAULT_SOURCE /* MAP_ANONYMOUS（glibc） */
#define _DARWIN_C_SOURCE /* MAP_ANONYMOUS（macOS） */
#define _POSIX_C_SOURCE 200809L

#include "port.h"

#include "gw_save.h"
#include "hal/hal.h"
#include "runtime/api.h"
#include "runtime/heap.h"
#include "runtime/loader.h"
#include "services/audio.h"
#include "services/log.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#define FRAME_US 16667u /* 60Hz */
#define KEY_US   60000u /* 脚本里每个键松开和按住各这么久 */

static port_shared *sh;
static const char *card_root, *saves_dir = ".";
static int log_frames;
static hal_audio_fill_fn audio_fill;
static uint32_t *buffers[2]; /* 帧缓冲：0x00RRGGBB，现代档的画面不丢颜色；经典档的 RGB565 显示时展开 */
static const uint32_t *shown;
static uint32_t show_count;
static int audio_by_clock;
static void (*on_tick)(void);
static void (*on_exit_fn)(int kind);
static uint32_t (*keys_from)(void);
#define MOUNTS 2
static const char *mount_prefix[MOUNTS], *mount_dir[MOUNTS];

/* 设备参数：默认是 gnw-zelda 的值，gw 按设备描述文件用命令行选项改（port_option）。
 * 游戏区：游戏与系统静态链接时只给启动器放游戏库，游戏本身用系统的堆；从游戏包加载代码时
 * （HAL_STATIC_GAME 为 0）它要能执行，在 port_init 里用 mmap 申请。 */
#define GAME_AREA_SIZE 741376u
#if !HAL_STATIC_GAME
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "apps/game.h"
#include "apps/shell.h"
#include "apps/ui.h"
#include "sandbox.h"
#else
#define sandbox_active() 0
#endif
static hal_device device = {
    .screen_width = 320,
    .screen_height = 240,
    .display_bpp = 4,
    .modern_width = 0,
    .buttons = 0xFF,
    .audio_rate = AUDIO_RATE,
    .backlight_levels = 10,
    .backlight_default = 6,
    .effects = 1,
    .auto_sleep = 1, /* 预览设备上的样子；libretro 核心用 --auto-sleep off 交给 RetroArch */
    .draw_budget = 1300000, /* 和 gnw-zelda 的设备描述文件一致 */
    .draw_costs = GWR_COSTS_GNW,
    .game_area_size = GAME_AREA_SIZE,
    .game_stack_max = 32u * 1024u,
    .id = "gnw-zelda",
    .card_games = 1,
};
static char device_id[32];

/* 电量：默认是充满的 100%（桌面上预览界面）；--battery none 表示没有电池（libretro 核心在 /sys 里找不到电池时），
 * --battery 百分比 表示用着电池、剩这么多（看电量低时的样子），脚本可以用 battery:N 改它，插着电到 100 时报充满。 */
static int no_battery, battery_percent = -1;
static char sleep_command[512];
static char host_name[32]; /* --host：运行 gwgo 的系统的名字 */
static char handheld_name[64], host_version[64]; /* --handheld、--host-version：那个系统写的型号和它的版本 */
/* 远程使用的租约：--remote-awake on 时一直有（gw launcher --awake），看没有自动休眠和待机。 */
static int remote_awake;

/* 每日一局的日期（--today）：给了就用它 */
static uint32_t utc_day;
static int utc_day_set;

int port_option(const char *name, const char *value)
{
    unsigned w, h, mask;
    if (strcmp(name, "--screen") == 0 && sscanf(value, "%ux%u", &w, &h) == 2 && w >= 320 && h >= 240 && w <= 4096 && h <= 4096) {
        device.screen_width = (uint16_t)w;
        device.screen_height = (uint16_t)h;
        return 1;
    }
    if (strcmp(name, "--device") == 0 && strlen(value) > 0 && strlen(value) < sizeof(device_id)) {
        strcpy(device_id, value);
        device.id = device_id;
        device.card_games = strcmp(device_id, "gnw-zelda") == 0;
        return 1;
    }
    if (strcmp(name, "--width") == 0 && sscanf(value, "%u", &w) == 1 && w >= 240 && w <= 427) {
        device.modern_width = (uint16_t)w;
        return 1;
    }
    if (strcmp(name, "--buttons") == 0 && sscanf(value, "%x", &mask) == 1) {
        device.buttons = mask & HAL_KEY_GAME_MASK;
        return 1;
    }
    if (strcmp(name, "--draw-costs") == 0 && (strcmp(value, "std") == 0 || strcmp(value, "gnw") == 0)) {
        device.draw_costs = (uint8_t)(strcmp(value, "gnw") == 0 ? GWR_COSTS_GNW : GWR_COSTS_STD);
        return 1;
    }
    if (strcmp(name, "--draw-budget") == 0 && strtoul(value, NULL, 0) >= 1) {
        device.draw_budget = (uint32_t)strtoul(value, NULL, 0);
        return 1;
    }
    if (strcmp(name, "--effects") == 0 && strtoul(value, NULL, 0) >= 1 && strtoul(value, NULL, 0) <= 255) {
        device.effects = (uint8_t)strtoul(value, NULL, 0);
        return 1;
    }
    if (strcmp(name, "--language") == 0) { /* 平台给定的语言（BCP 47 短码）：设置里没有 Language；不认识的码按英文 */
        device.language = (uint8_t)(1u + (strcmp(value, "zh-Hans") == 0 ? GW_LANG_ZH_HANS : GW_LANG_EN));
        return 1;
    }
    if (strcmp(name, "--today") == 0 && value[0] >= '0' && value[0] <= '9') { /* 每日一局的日期：1970-01-01 起的天数，0 是不知道 */
        utc_day = (uint32_t)strtoul(value, NULL, 10);
        utc_day_set = 1;
        return 1;
    }
    if (strcmp(name, "--rumble") == 0 && (strcmp(value, "on") == 0 || strcmp(value, "pass") == 0)) {
        device.rumble = strcmp(value, "on") == 0 ? 1u : 2u;
        return 1;
    }
    if (strcmp(name, "--tv-output") == 0 && strcmp(value, "on") == 0) { /* 能接电视：设置里有 TV output */
        device.tv_output = 1;
        return 1;
    }
    if (strcmp(name, "--stock-system") == 0 && strcmp(value, "on") == 0) { /* 还有原厂系统：设置里有 Original system */
        device.stock_system = 1;
        return 1;
    }
    if (strcmp(name, "--auto-sleep") == 0 && strcmp(value, "off") == 0) {
        device.auto_sleep = 0;
        return 1;
    }
    if (strcmp(name, "--host") == 0) { /* 运行在别的系统里（libretro 核心）：设置里有 Back to <名字> */
        snprintf(host_name, sizeof(host_name), "%s", value);
        device.host = host_name[0] != '\0' ? host_name : NULL;
        return 1;
    }
    if (strcmp(name, "--handheld") == 0) {
        snprintf(handheld_name, sizeof(handheld_name), "%s", value);
        device.handheld = handheld_name[0] != '\0' ? handheld_name : NULL;
        return 1;
    }
    if (strcmp(name, "--host-version") == 0) {
        snprintf(host_version, sizeof(host_version), "%s", value);
        device.host_version = host_version[0] != '\0' ? host_version : NULL;
        return 1;
    }
    if (strcmp(name, "--sleep") == 0) { /* off：设置里没有 Sleep；别的是休眠时运行的命令（醒来后返回） */
        device.no_sleep = strcmp(value, "off") == 0;
        snprintf(sleep_command, sizeof(sleep_command), "%s", device.no_sleep ? "" : value);
        return 1;
    }
    if (strcmp(name, "--battery") == 0 && value[0] >= '0' && value[0] <= '9' && atoi(value) <= 100) {
        battery_percent = atoi(value);
        return 1;
    }
    if (strcmp(name, "--remote-awake") == 0 && strcmp(value, "on") == 0) {
        remote_awake = 1;
        return 1;
    }
    if (strcmp(name, "--battery") == 0 && strcmp(value, "none") == 0) {
        no_battery = 1;
        return 1;
    }
    if (strcmp(name, "--game-ram") == 0 && strtoul(value, NULL, 0) >= GAME_AREA_SIZE) {
        device.game_area_size = (uint32_t)strtoul(value, NULL, 0);
        return 1;
    }
    return 0;
}

/* 日志：运行时写的每一行输出到标准错误；运行单个游戏时前面加帧号，并去掉设备日志里的 "game: " 前缀。 */
static void log_sink(const char *text, uint32_t len)
{
    static char line[256];
    static size_t n;
    for (uint32_t i = 0; i < len; i++) {
        if (text[i] != '\n') {
            if (n < sizeof(line) - 1) {
                line[n++] = text[i];
            }
            continue;
        }
        line[n] = '\0';
        n = 0;
        if (log_frames) {
            fprintf(stderr, "[frame %u] %s\n", api_frames(), strncmp(line, "game: ", 6) == 0 ? line + 6 : line);
        } else {
            fprintf(stderr, "%s\n", line);
        }
    }
}

void port_init(port_shared *shared, const char *card, const char *save_dir, int frame_prefix, int clock_audio)
{
    sh = shared;
    audio_by_clock = clock_audio;
    for (int i = 0; i < 2; i++) {
        buffers[i] = calloc((size_t)device.screen_width * device.screen_height, sizeof(uint32_t));
    }
    shown = buffers[0];
#if HAL_STATIC_GAME
    device.game_area = calloc(device.game_area_size, 1);
#else
    /* 环境变量 GWGO_LOAD_OFFSET_PAGES 把游戏区往后挪若干页：测试用它验证游戏加载到不同地址结果相同。 */
    const char *env = getenv("GWGO_LOAD_OFFSET_PAGES");
    size_t offset = (env != NULL ? strtoul(env, NULL, 0) : 0) * 4096u;
    uint8_t *mem = mmap(NULL, offset + device.game_area_size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        perror("mmap");
        exit(3);
    }
    device.game_area = mem + offset;
#endif
    card_root = card;
    saves_dir = save_dir != NULL ? save_dir : ".";
    log_frames = frame_prefix;
    log_set_sink(log_sink);
}

void port_on_tick(void (*fn)(void)) { on_tick = fn; }
void port_on_exit(void (*fn)(int kind)) { on_exit_fn = fn; }
const uint32_t *port_shown(void) { return shown; }
uint32_t port_show_count(void) { return show_count; }

#if HAL_STATIC_GAME
/* ---- 游戏堆（runtime/heap.h）：用系统 malloc，这样 ASan 能查越界；按设备的规则记账（HEAP_COST），
 * 所以两边的 heap_free 相同。 ---- */

typedef struct {
    uint64_t size;
    uint64_t pad;
} heap_hdr;
static uint32_t heap_total, heap_used, heap_max;

void heap_init(uintptr_t start, uint32_t size)
{
    (void)start;
    heap_total = size & ~7u;
    heap_used = 0;
    heap_max = 0;
}

void *heap_alloc(uint32_t bytes)
{
    uint64_t cost = 8u + (((uint64_t)bytes + 7u) & ~(uint64_t)7u);
    if (cost > heap_total - heap_used) {
        return NULL;
    }
    heap_hdr *h = malloc(sizeof(heap_hdr) + bytes);
    if (h == NULL) {
        return NULL;
    }
    h->size = bytes;
    heap_used += (uint32_t)cost;
    if (heap_used > heap_max) {
        heap_max = heap_used;
    }
    return h + 1;
}

int heap_free(void *p)
{
    if (p != NULL) {
        heap_hdr *h = (heap_hdr *)p - 1;
        heap_used -= HEAP_COST((uint32_t)h->size);
        free(h);
    }
    return 0;
}

uint32_t heap_available(void)
{
    return heap_total - heap_used;
}

uint32_t heap_peak(void)
{
    return heap_max;
}
#endif

/* ---- 平台接口（hal/hal.h）：只实现可移植运行时用到的部分 ---- */

const hal_device *hal_device_info(void) { return &device; }
uint32_t hal_cpu_hz(void) { return 0; }
void hal_backlight(uint32_t level) { (void)level; }
/* 震动：没有马达的设备什么都不做（和设备一样）；有的记下强度，开始和停下时写日志（gw run、gw test 的日志里看得到）。 */
void hal_rumble(uint32_t strength)
{
    uint8_t s = (uint8_t)(strength > 255u ? 255u : strength);
    if (device.rumble == 0u || sh == NULL || s == sh->rumble) {
        return;
    }
    if (s == 0u || sh->rumble == 0u) {
        log_printf("rumble %u\n", (unsigned)s);
    }
    sh->rumble = s;
}
/* 接电视的设置：桌面上没有电视，能接电视的设备上设置变了写日志（默认的不写）。 */
void hal_tv_output(uint32_t mode, int screen_on)
{
    static uint32_t last_mode;
    static int last_screen;
    if (device.tv_output && (mode != last_mode || screen_on != last_screen)) {
        log_printf("tv output %u, handheld screen %s\n", (unsigned)mode, screen_on ? "on" : "off");
    }
    last_mode = mode;
    last_screen = screen_on;
}
uint32_t hal_cycles(void) { return 0; }

/* 真实的单调时钟（不是虚拟时钟）：只用来报告桌面上每帧的耗时，不影响结果。 */
uint32_t hal_micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}

/* 时间：虚拟时钟。 */
/* 启动器：随虚拟时钟从混音器取声音（相当于设备的音频中断），有输出文件时写进去（gw launcher --audio）。 */
static int audio_out = -1;
static uint64_t audio_due; /* 还没取的时间，单位是 1/1000000 个采样 */

void port_audio_out(int fd)
{
    audio_out = fd;
}

static void pull_audio(uint32_t us)
{
    static int16_t buf[1024];
    audio_due += (uint64_t)us * AUDIO_RATE;
    while (audio_due >= 1000000u) {
        uint64_t n = audio_due / 1000000u;
        n = n > 1024u ? 1024u : n;
        port_audio(buf, (uint32_t)n);
        if (audio_out >= 0 && write(audio_out, buf, (size_t)n * sizeof(int16_t)) < 0) {
            audio_out = -1;
        }
        audio_due -= n * 1000000u;
    }
}

static void advance(uint32_t us)
{
    sh->clock_us += us;
    if (audio_by_clock) {
        pull_audio(us);
    }
    if (on_tick != NULL) {
        on_tick();
    }
}
uint32_t hal_millis(void) { return (uint32_t)(sh->clock_us / 1000u); }

/* --today 给了就用它（gw test、gw replay），否则看电脑的时钟（gw run、libretro 核心）。 */
uint32_t hal_utc_day(void)
{
    uint32_t day = utc_day_set ? utc_day : (uint32_t)(time(NULL) / 86400);
    return utc_day_set || day >= HAL_DAY_SANE ? day : 0u;
}
void hal_delay_ms(uint32_t ms) { advance(ms * 1000u); }
void hal_deadline(uint32_t ms, void (*fn)(void))
{
    (void)ms; /* 桌面上游戏不会卡住不返回，限时回调用不上 */
    (void)fn;
}
int hal_in_callback(void) { return 0; }

/* 按键：运行单个游戏时按键直接交给 host_frame，这里只给启动器的脚本用。 */
void port_press(const uint32_t *keys, uint32_t n)
{
    if (port_keys_done()) {
        sh->script_len = 0;
        sh->script_start = sh->clock_us;
    }
    for (uint32_t i = 0; i < n && sh->script_len < PORT_SCRIPT_MAX; i++) {
        sh->script[sh->script_len++] = keys[i];
    }
}
static uint64_t script_end(void)
{
    return sh->script_start + (uint64_t)sh->script_len * 2u * KEY_US;
}
void port_hold(uint32_t keys, uint64_t us)
{
    uint64_t from = port_keys_done() ? sh->clock_us : script_end();
    sh->hold_key = keys;
    sh->hold_from = from + KEY_US; /* 和别的键一样先松开一会儿 */
    sh->hold_until = sh->hold_from + us;
}
int port_keys_done(void)
{
    return (sh->clock_us - sh->script_start) / (2u * KEY_US) >= sh->script_len && sh->clock_us >= sh->hold_until;
}
void port_keys_from(uint32_t (*fn)(void)) { keys_from = fn; }
uint32_t hal_keys(void)
{
    if (keys_from != NULL) {
        return keys_from();
    }
    uint64_t t = sh->clock_us - sh->script_start;
    uint64_t slot = t / (2u * KEY_US);
    uint32_t held = sh->clock_us >= sh->hold_from && sh->clock_us < sh->hold_until ? sh->hold_key : 0u;
    return (slot < sh->script_len && t % (2u * KEY_US) >= KEY_US ? sh->script[slot] : 0) | held;
}

/* 显示：两块内存帧缓冲。显示一帧时虚拟时钟前进一帧。 */
void *hal_display_buffer(uint32_t i) { return i < 2u ? buffers[i] : NULL; }
int hal_display_on(const void *fb)
{
    shown = fb;
    show_count++;
    return 0;
}
void hal_display_idle(int (*fn)(void)) { (void)fn; } /* 桌面上读文件不花时间，每帧的兜底就够 */

void hal_display_show(const void *fb)
{
    shown = fb;
    show_count++;
    advance(FRAME_US);
}

/* 音频输出：不实时播放，每运行一帧向混音器取这一帧的采样。 */
int hal_audio_start(uint32_t rate_hz, hal_audio_fill_fn fill)
{
    (void)rate_hz;
    audio_fill = fill;
    return 0;
}
void hal_audio_stop(void) { audio_fill = NULL; }
void hal_audio_lock(void) {}
void hal_audio_unlock(void) {}
void port_audio(int16_t *out, uint32_t n)
{
    if (audio_fill != NULL) {
        audio_fill(out, n);
    } else {
        memset(out, 0, n * sizeof(int16_t));
    }
}

/* 文件：POSIX。有存储卡目录时，路径都在它下面；没有时路径原样使用，只有 "@saves/..." 换成存档目录。 */
#define SAVES "@saves" /* host.c 用同一个名字调用 save_select_dir */
#define POWERCUT_EXIT 75
static int powercut_percent = -1; /* 下一次存档在写到这个百分比时断电；-1 表示不断电 */
static int64_t write_budget = -1;

void port_mount(const char *prefix, const char *dir)
{
    for (int i = 0; i < MOUNTS; i++) {
        if (mount_prefix[i] == NULL || strcmp(mount_prefix[i], prefix) == 0) {
            mount_prefix[i] = prefix;
            mount_dir[i] = dir;
            return;
        }
    }
}

static const char *resolve(const char *path, char *buf, size_t n)
{
    size_t k = strlen(SAVES);
    for (int i = 0; card_root != NULL && i < MOUNTS && mount_prefix[i] != NULL; i++) {
        size_t m = strlen(mount_prefix[i]);
        if (strncmp(path, mount_prefix[i], m) == 0 && path[m] == '/') {
            snprintf(buf, n, "%s%s", mount_dir[i], path + m);
            return buf;
        }
    }
    if (card_root != NULL) {
        snprintf(buf, n, "%s%s%s", card_root, path[0] == '/' ? "" : "/", path);
        return buf;
    }
    if (strncmp(path, SAVES, k) == 0 && (path[k] == '/' || path[k] == '\0')) {
        snprintf(buf, n, "%s%s", saves_dir, path + k);
        return buf;
    }
    return path;
}

static FILE *fp_of(hal_file *f)
{
    FILE *fp;
    memcpy(&fp, f, sizeof(fp));
    return fp;
}

static int os_error(void)
{
    return errno == ENOENT ? HAL_ERR_NOT_FOUND : errno == EEXIST ? HAL_ERR_EXIST : HAL_ERR_IO;
}

#if !HAL_STATIC_GAME
static int hal_result(int r) /* 沙箱的返回值（负的 errno）换成平台接口的 */
{
    errno = r < 0 ? -r : 0;
    return r < 0 ? os_error() : 0;
}
#endif

int hal_file_open(hal_file *f, const char *path, hal_open_mode mode)
{
    char buf[1100];
    FILE *fp;
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        static const int how[] = {[HAL_OPEN_READ] = SANDBOX_READ, [HAL_OPEN_CREATE] = SANDBOX_CREATE, [HAL_OPEN_NEW] = SANDBOX_NEW,
                                  [HAL_OPEN_APPEND] = SANDBOX_APPEND, [HAL_OPEN_UPDATE] = SANDBOX_UPDATE};
        fp = sandbox_fopen(path, how[mode]);
        if (fp == NULL) {
            return os_error();
        }
        memcpy(f, &fp, sizeof(fp));
        return 0;
    }
#endif
    path = resolve(path, buf, sizeof(buf));
    switch (mode) {
    case HAL_OPEN_READ:
        fp = fopen(path, "rb");
        break;
    case HAL_OPEN_CREATE:
        fp = fopen(path, "wb");
        break;
    case HAL_OPEN_NEW:
        fp = fopen(path, "wbx");
        break;
    case HAL_OPEN_APPEND:
        fp = fopen(path, "ab");
        break;
    default: /* HAL_OPEN_UPDATE */
        fp = fopen(path, "r+b");
        if (fp == NULL && errno == ENOENT) {
            fp = fopen(path, "w+b");
        }
        break;
    }
    if (fp == NULL) {
        return os_error();
    }
    memcpy(f, &fp, sizeof(fp));
    return 0;
}

int hal_file_close(hal_file *f)
{
    return fclose(fp_of(f)) == 0 ? 0 : HAL_ERR_IO;
}

int hal_file_read(hal_file *f, void *buf, uint32_t len, uint32_t *done)
{
    FILE *fp = fp_of(f);
    *done = (uint32_t)fread(buf, 1, len, fp);
    return ferror(fp) ? HAL_ERR_IO : 0;
}

/* 模拟断电（powercut 命令）：gw_save_store 先写文件头再写数据，从文件头算出这次存档的总字节数，
 * 写到指定的百分比时立即结束进程。 */
int hal_file_write(hal_file *f, const void *buf, uint32_t len, uint32_t *done)
{
    FILE *fp = fp_of(f);
    if (powercut_percent >= 0 && len == sizeof(gw_save_header)) {
        gw_save_header h;
        memcpy(&h, buf, sizeof(h));
        if (h.magic == GW_SAVE_MAGIC) {
            write_budget = ((int64_t)sizeof(h) + h.len) * powercut_percent / 100;
            powercut_percent = -1;
        }
    }
    uint32_t n = len;
    int cut = write_budget >= 0 && (int64_t)n > write_budget;
    if (cut) {
        n = (uint32_t)write_budget;
    }
    *done = (uint32_t)fwrite(buf, 1, n, fp);
    if (write_budget >= 0) {
        write_budget -= n;
    }
    if (cut) {
        fprintf(stderr, "[frame %u] power cut while saving\n", api_frames());
        fflush(NULL);
        _exit(POWERCUT_EXIT);
    }
    return *done == n ? 0 : HAL_ERR_IO;
}

int hal_file_seek(hal_file *f, uint32_t offset)
{
    return fseek(fp_of(f), (long)offset, SEEK_SET) == 0 ? 0 : HAL_ERR_IO;
}

uint32_t hal_file_tell(hal_file *f)
{
    return (uint32_t)ftell(fp_of(f));
}

uint32_t hal_file_size(hal_file *f)
{
    FILE *fp = fp_of(f);
    fflush(fp);
    off_t at = lseek(fileno(fp), 0, SEEK_CUR), end = lseek(fileno(fp), 0, SEEK_END); /* 沙箱里不能用 fstat */
    lseek(fileno(fp), at, SEEK_SET);
    return at >= 0 && end >= 0 ? (uint32_t)end : 0;
}

int hal_file_sync(hal_file *f)
{
    return fflush(fp_of(f)) == 0 ? 0 : HAL_ERR_IO;
}

int hal_file_flush(hal_file *f)
{
    return hal_file_sync(f);
}

static DIR *dir_of(hal_dir *d)
{
    DIR *p;
    memcpy(&p, d, sizeof(p));
    return p;
}

int hal_dir_open(hal_dir *d, const char *path)
{
    char buf[1100];
    if (sandbox_active()) { /* 沙箱里的游戏不看目录 */
        return HAL_ERR_NOT_FOUND;
    }
    DIR *p = opendir(resolve(path, buf, sizeof(buf)));
    if (p == NULL) {
        return os_error();
    }
    memcpy(d, &p, sizeof(p));
    return 0;
}

int hal_dir_read(hal_dir *d, hal_dirent *out)
{
    DIR *p = dir_of(d);
    struct dirent *e;
    struct stat st;
    out->name[0] = '\0';
    while ((e = readdir(p)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0 || strlen(e->d_name) >= sizeof(out->name) ||
            fstatat(dirfd(p), e->d_name, &st, 0) != 0) {
            continue;
        }
        strcpy(out->name, e->d_name);
        out->size = (uint32_t)st.st_size;
        out->mtime = (uint32_t)st.st_mtime;
        out->is_dir = S_ISDIR(st.st_mode);
        break;
    }
    return 0;
}

int hal_dir_close(hal_dir *d)
{
    return closedir(dir_of(d)) == 0 ? 0 : HAL_ERR_IO;
}

int hal_fs_mount(void) { return 0; }
int hal_fs_unmount(void) { return 1; }
const char *hal_fs_type(void) { return "host"; }
/* 桌面上的卡是一个目录，所在磁盘的容量没有意义，还会让 System info 页的截图每次不同：报一张固定的 32GB 卡。 */
int hal_fs_usage(uint32_t *free_mb, uint32_t *total_mb)
{
    *free_mb = 30000;
    *total_mb = 30436;
    return 0;
}

int hal_mkdir(const char *path)
{
    char buf[1100];
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        return hal_result(sandbox_mkdir(path));
    }
#endif
    return mkdir(resolve(path, buf, sizeof(buf)), 0777) == 0 ? 0 : os_error();
}

int hal_remove(const char *path)
{
    char buf[1100];
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        return hal_result(sandbox_remove(path));
    }
#endif
    return remove(resolve(path, buf, sizeof(buf))) == 0 ? 0 : os_error();
}

int hal_rename(const char *from, const char *to)
{
    char a[1100], b[1100];
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        return hal_result(sandbox_rename(from, to));
    }
#endif
    return rename(resolve(from, a, sizeof(a)), resolve(to, b, sizeof(b))) == 0 ? 0 : os_error();
}

void port_powercut(int percent)
{
    powercut_percent = percent;
}

/* ---- 重启、崩溃现场、游戏代码、电源 ---- */

/* 重启：把启动参数留在共享的状态里，结束这个进程，由 launcher.c 的父进程再起一个（相当于软复位）。 */
void hal_restart(const void *args, uint32_t len)
{
    sh->boot_len = len > sizeof(sh->boot_args) ? (uint32_t)sizeof(sh->boot_args) : len;
    memcpy(sh->boot_args, args, sh->boot_len);
    on_exit_fn(PORT_RESTART);
    abort();
}

uint32_t hal_boot_args_take(void *out, uint32_t size)
{
    uint32_t len = sh->boot_len;
    memcpy(out, sh->boot_args, len < size ? len : size);
    sh->boot_len = 0;
    return len;
}

/* 桌面上的栈和设备上的不可比（64 位、ASan），不统计。 */
void hal_stack_mark(void) {}
uint32_t hal_stack_peak(void) { return 0; }

/* 桌面上的崩溃由 ASan 和系统报告，不留崩溃现场。 */
void hal_crash_set_game(const char *id, uintptr_t base, uint32_t size)
{
    (void)id;
    (void)base;
    (void)size;
}
void hal_crash_clear_game(void) {}
uint32_t hal_crash_take(char *text)
{
    (void)text;
    return 0;
}

int hal_code_ready(void *addr, uint32_t len, uint32_t text)
{
    (void)text;
    __builtin___clear_cache((char *)addr, (char *)addr + len);
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        return sandbox_seal(addr, text);
    }
#endif
    return 0;
}

/* ---- 沙箱（docs/sandbox.md）：libretro 核心。运行时已经在 RetroArch 的一个子进程里，沙箱是它再分出来的一个；
 * 画面、声音和按键在共享内存里，不用打开设备。 ---- */
#if HAL_STATIC_GAME
int hal_sandbox_supported(void) { return 0; }
int hal_sandbox_judge(int (*fn)(const char *path, char *reason, uint32_t cap), const char *path, char *reason, uint32_t cap)
{
    return fn(path, reason, cap);
}
int hal_sandbox_start(const char *path, const char *id)
{
    (void)path;
    (void)id;
    return -1;
}
int hal_sandbox_lock(void) { return -1; }
int hal_sandbox_active(void) { return 0; }
uint32_t hal_sandbox_seconds(void) { return 0; }
#else
enum { ASK_SLEEP };
static char sandbox_path[192];

static int32_t sandbox_do(uint32_t op, uint32_t arg)
{
    (void)arg;
    if (op == ASK_SLEEP) {
        sandbox_pause(1);
        hal_sleep();
        sandbox_pause(0);
        return 0;
    }
    return -EACCES;
}

/* 沙箱里的游戏结束了。启动参数在共享内存里，是它写的，只留“回主菜单”和“重新打开自己”；没打招呼就结束的
 * （崩溃、用了不放行的系统调用）回主菜单。 */
__attribute__((noreturn)) static void sandbox_ended(int status, const void *shared)
{
    (void)shared;
    int clean = WIFEXITED(status) && (WEXITSTATUS(status) == PORT_RESTART || WEXITSTATUS(status) == PORT_POWER_OFF || WEXITSTATUS(status) == PORT_EXIT);
    sh->boot_len = game_sandbox_ended(sandbox_path, sandbox_stop_clock(), clean, sh->boot_args, sizeof(sh->boot_args));
    if (clean) {
        _exit(WEXITSTATUS(status)); /* 外壳等的是这个进程，这时才接着往下走 */
    }
    fprintf(stderr, "port: the game ended unexpectedly (status 0x%x)\n", (unsigned)status);
    on_exit_fn(PORT_RESTART);
    abort();
}

int hal_sandbox_supported(void) { return sandbox_supported(); }
int hal_sandbox_active(void) { return sandbox_active(); }
uint32_t hal_sandbox_seconds(void) { return sandbox_seconds(); }
int hal_sandbox_judge(int (*fn)(const char *path, char *reason, uint32_t cap), const char *path, char *reason, uint32_t cap)
{
    return sandbox_judge(fn, path, reason, cap);
}
int hal_sandbox_start(const char *path, const char *id)
{
    static const sandbox_host host = {sandbox_do, loader_trial_tick, sandbox_ended};
    static char file[1100];
    uint32_t bars;
    (void)ui_net_link(&bars); /* 沙箱里读不到：先读好，进去以后用这时的 */
    snprintf(sandbox_path, sizeof(sandbox_path), "%s", path);
    const char *real = resolve(path, file, sizeof(file));
    const sandbox_game g = {card_root, sandbox_path, real, id};
    return card_root != NULL ? sandbox_start(&g, &host, NULL) : -1;
}
int hal_sandbox_lock(void)
{
    /* 游戏区原来是可写可执行的：先去掉执行，装好代码后只有指令能执行（hal_code_ready）。 */
    return mprotect(device.game_area, device.game_area_size, PROT_READ | PROT_WRITE) == 0 ? sandbox_lock(NULL, 0, NULL, 0) : -1;
}
#endif

void hal_battery_read(hal_battery *out)
{
    int percent = sh != NULL && sh->battery != 0 && battery_percent >= 0 ? sh->battery - 1 : battery_percent;
    out->raw = -1;
    out->percent = no_battery ? 0u : percent >= 0 ? (uint32_t)percent : 100u;
    out->charge = no_battery                ? HAL_CHARGE_NO_BATTERY
                  : percent < 0             ? HAL_CHARGE_FULL
                  : sh != NULL && sh->plugged ? (percent >= 100 ? HAL_CHARGE_FULL : HAL_CHARGE_CHARGING)
                                            : HAL_CHARGE_DISCHARGING;
}

/* 休眠：有 --sleep 给的命令时运行它（libretro 核心里是系统的休眠命令，醒来后才返回），没有时立刻“唤醒”。 */
void hal_sleep(void)
{
#if !HAL_STATIC_GAME
    if (sandbox_active()) {
        (void)sandbox_request(ASK_SLEEP, 0);
        return;
    }
#endif
    if (sleep_command[0] != '\0' && system(sleep_command) != 0) {
        fprintf(stderr, "port: %s failed\n", sleep_command);
    }
}
void hal_standby(int on) { (void)on; }
int hal_remote_awake(void) { return remote_awake; }
int hal_standby_wake(void) { return 0; }
uint32_t hal_display_stale(void) { return 0; }

void hal_power_off(void)
{
    on_exit_fn(PORT_POWER_OFF);
    abort();
}

void hal_exit(void)
{
    on_exit_fn(PORT_EXIT);
    abort();
}
