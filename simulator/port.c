/* The port layer of the Host Runtime: the platform interface (hal/hal.h) implemented on the desktop, plus a
 * game heap that uses the system malloc.
 * Time is virtual (it only advances in delays and when a frame is shown) and keys come from a script, so
 * results are deterministic. */
#define _DEFAULT_SOURCE /* MAP_ANONYMOUS (glibc) */
#define _DARWIN_C_SOURCE /* MAP_ANONYMOUS (macOS) */
#define _POSIX_C_SOURCE 200809L

#include "port.h"

#include "gw_save.h"
#include "hal/hal.h"
#include "hd_memory.h"
#include "runtime/api.h"
#include "runtime/heap.h"
#include "runtime/loader.h"
#include "services/audio.h"
#include "services/log.h"

#include <dirent.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#define FRAME_US 16667u /* 60Hz */
#define KEY_US   60000u /* how long each key in the script is released and then held */

static port_shared *sh;
static const char *card_root, *saves_dir = ".";
static int log_frames;
static hal_audio_fill_fn audio_fill;
static uint32_t *buffers[2]; /* framebuffers: 0x00RRGGBB, so modern-profile pictures lose no color; RGB565 of the
                              * classic profile is expanded when shown */
static const uint32_t *shown;
static uint32_t show_count;
static int audio_by_clock;
static void (*on_tick)(void);
static void (*on_exit_fn)(int kind);
static uint32_t (*keys_from)(void);
#define MOUNTS 2
static const char *mount_prefix[MOUNTS], *mount_dir[MOUNTS];

/* Device parameters: the defaults are those of gnw-zelda; gw changes them with command-line options from the device
 * description file (port_option).
 * The game area: when the game is statically linked with the system it only holds the launcher's game library, and
 * the game itself uses the system heap. When code is loaded from the game package (HAL_STATIC_GAME is 0) it must be
 * executable, and port_init allocates it with mmap. */
#define GAME_AREA_SIZE 741376u
#if !HAL_STATIC_GAME
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "apps/game.h"
#include "apps/online.h"
#include "apps/shell.h"
#include "apps/ui.h"
#include "parallel.h"
static uint32_t draw_threads = 1; /* --draw-threads */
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
    .auto_sleep = 1, /* as it looks on the previewed device; the libretro core uses --auto-sleep off to
                      * leave it to RetroArch */
    .draw_budget = 1300000, /* same as the device description file of gnw-zelda */
    .draw_costs = GWR_COSTS_GNW,
    .game_area_size = GAME_AREA_SIZE,
    .game_stack_max = 32u * 1024u,
    .id = "gnw-zelda",
    .card_games = 1,
};
static char device_id[32];

/* Battery: a full 100% by default (for previewing the UI on the desktop). --battery none means there is no
 * battery (used by the libretro core when it finds none in /sys). --battery <percent> means running on battery
 * with this much left (to see what a low battery looks like); a script can change it with battery:N, and when
 * plugged in it reports full at 100. */
static int no_battery, battery_percent = -1;
static char sleep_command[512];
static char host_name[32]; /* --host: the name of the system gwgo runs on */
static char model_name[32], player_name[32]; /* --model and --player: what handheld.json says */
static char handheld_name[64], host_version[64]; /* --handheld and --host-version: the model that system
                                                  * reports, and its version */
/* The lease for remote use: with --remote-awake on there always is one (gw launcher --awake), to see the system
 * without auto sleep or standby. */
static int remote_awake;

/* The date of the daily run (--today): used when it is given */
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
    if (strcmp(name, "--hd-memory") == 0 && strtoul(value, NULL, 0) >= 1 && strtoul(value, NULL, 0) <= HAL_HD_MEMORY_MAX >> 20) {
        device.hd_memory_share = (uint32_t)strtoul(value, NULL, 0) << 20;
        return 1;
    }
    if (strcmp(name, "--live-budget") == 0) {
        device.live_budget = strcmp(value, "on") == 0;
        return 1;
    }
    if (strcmp(name, "--effects-on") == 0) { /* gw test: exactly these effects of the game, as bits in hexadecimal */
        device.effects_fixed = EFFECTS_FIXED | (uint32_t)strtoul(value, NULL, 16);
        return 1;
    }
    if (strcmp(name, "--effects") == 0 && strtoul(value, NULL, 0) >= 1 && strtoul(value, NULL, 0) <= 255) {
        device.effects = (uint8_t)strtoul(value, NULL, 0);
        return 1;
    }
#if !HAL_STATIC_GAME
    if (strcmp(name, "--draw-threads") == 0) { /* "auto": as many as suit this machine */
        draw_threads = strcmp(value, "auto") == 0 ? 0u : (uint32_t)strtoul(value, NULL, 10);
        return 1;
    }
#endif
    if (strcmp(name, "--language") == 0) { /* the language given by the platform (a BCP 47 short code): there is no
                                            * Language in the settings; unknown codes count as English */
        device.language = (uint8_t)(1u + (strcmp(value, "zh-Hans") == 0 ? GW_LANG_ZH_HANS : GW_LANG_EN));
        return 1;
    }
    if (strcmp(name, "--today") == 0 && value[0] >= '0' && value[0] <= '9') { /* the date of the daily run: days since
                                                                               * 1970-01-01, 0 means unknown */
        utc_day = (uint32_t)strtoul(value, NULL, 10);
        utc_day_set = 1;
        return 1;
    }
    if (strcmp(name, "--rumble") == 0 && (strcmp(value, "on") == 0 || strcmp(value, "pass") == 0)) {
        device.rumble = strcmp(value, "on") == 0 ? 1u : 2u;
        return 1;
    }
    if (strcmp(name, "--tv-output") == 0 && strcmp(value, "on") == 0) { /* a TV can be connected: the
                                                                         * settings have TV output */
        device.tv_output = 1;
        return 1;
    }
    if (strcmp(name, "--stock-system") == 0 && strcmp(value, "on") == 0) { /* the original system is also there: the
                                                                            * settings have Original system */
        device.stock_system = 1;
        return 1;
    }
    if (strcmp(name, "--auto-sleep") == 0 && strcmp(value, "off") == 0) {
        device.auto_sleep = 0;
        return 1;
    }
    if (strcmp(name, "--host") == 0) { /* running inside another system (the libretro core): the
                                        * settings have Back to <name> */
        snprintf(host_name, sizeof(host_name), "%s", value);
        device.host = host_name[0] != '\0' ? host_name : NULL;
        return 1;
    }
    if (strcmp(name, "--model") == 0) {
        snprintf(model_name, sizeof(model_name), "%s", value);
        device.model = model_name;
        return 1;
    }
    if (strcmp(name, "--player") == 0) {
        snprintf(player_name, sizeof(player_name), "%s", value);
        device.player = player_name;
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
    if (strcmp(name, "--sleep") == 0) { /* off: there is no Sleep in the settings; anything else is a command to run
                                         * for sleep (it returns after waking up) */
        device.no_sleep = strcmp(value, "off") == 0;
        snprintf(sleep_command, sizeof(sleep_command), "%s", device.no_sleep ? "" : value);
        return 1;
    }
    if (strcmp(name, "--power-off") == 0) { /* off: there is no Power off in the settings */
        device.no_power_off = strcmp(value, "off") == 0;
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

/* Log: every line written at runtime goes to standard error. When running a single game, the frame number is put in
 * front and the "game: " prefix of the device log is removed. */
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
    /* The environment variable GWGO_LOAD_OFFSET_PAGES moves the game area back by that many pages: tests use it to
     * verify that results are the same when the game is loaded at a different address. */
    const char *env = getenv("GWGO_LOAD_OFFSET_PAGES");
    size_t offset = (env != NULL ? strtoul(env, NULL, 0) : 0) * 4096u;
    uint8_t *mem = mmap(NULL, offset + device.game_area_size, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED) {
        perror("mmap");
        exit(3);
    }
    device.game_area = mem + offset;
#endif
    hd_memory_reserve(&device);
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
/* ---- The game heap (runtime/heap.h): uses the system malloc so that ASan can find out-of-bounds accesses, and
 * counts by the device's rule (HEAP_COST), so gw->mem->heap_free is the same on both sides. ---- */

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

/* ---- Platform interface (hal/hal.h): only the parts the portable runtime uses ---- */

const hal_device *hal_device_info(void) { return &device; }
uint32_t hal_cpu_hz(void) { return 0; }
void hal_backlight(uint32_t level) { (void)level; }
/* Rumble: does nothing on a device without a motor (same as the device); otherwise records the strength and logs when
 * it starts and stops (visible in the logs of gw run and gw test). */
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
/* TV settings: the desktop has no TV; for devices that can connect one, changes of the setting are logged
 * (the defaults are not). */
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

/* The real monotonic clock (not the virtual one): only used to report the time per frame on the desktop; it
 * does not affect results. */
/* Drawing in bands (runtime/draw.h). GWGO_DRAW_BANDS and GWGO_DRAW_THREADS are for tests. */
static uint32_t env_number(const char *name)
{
    const char *env = getenv(name);
    return env != NULL ? (uint32_t)strtoul(env, NULL, 10) : 0u;
}
#if HAL_STATIC_GAME
uint32_t hal_draw_bands(void)
{
    static int asked;
    static uint32_t bands;
    if (!asked) {
        bands = env_number("GWGO_DRAW_BANDS");
        asked = 1;
    }
    return bands;
}
void hal_draw_run(void (*fn)(uint32_t band), uint32_t bands)
{
    for (uint32_t i = 0; i < bands; i++) {
        fn(i);
    }
}
#else
static uint32_t draw_threads_start(void)
{
    static uint32_t want;
    if (want == 0) {
        want = env_number("GWGO_DRAW_THREADS");
        want = want != 0 ? want : draw_threads != 0 ? draw_threads : parallel_threads();
    }
    return want < 2u ? 1u : parallel_start(want);
}
uint32_t hal_draw_bands(void)
{
    /* Two bands per thread: the cores may differ in speed, and a fast one then takes more of them. */
    const uint32_t threads = draw_threads_start();
    return threads < 2u ? 0u : threads * 2u;
}
void hal_draw_run(void (*fn)(uint32_t band), uint32_t bands) { parallel_run(fn, bands); }
#endif

uint32_t hal_micros(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}

/* Time: the virtual clock. */
/* Launcher: takes audio from the mixer as the virtual clock advances (like the audio interrupt on the device), and
 * writes it to the output file when there is one (gw launcher --audio). */
static int audio_out = -1;
static uint64_t audio_due; /* time not yet taken, in 1/1000000 of a sample */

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

/* Uses --today when given (gw test, gw replay); otherwise the computer's clock (gw run, the libretro core). */
uint32_t hal_utc_day(void)
{
    uint32_t day = utc_day_set ? utc_day : (uint32_t)(time(NULL) / 86400);
    return utc_day_set || day >= HAL_DAY_SANE ? day : 0u;
}
void hal_delay_ms(uint32_t ms) { advance(ms * 1000u); }
void hal_deadline(uint32_t ms, void (*fn)(void))
{
    (void)ms; /* on the desktop a game never gets stuck without returning, so the deadline callback is not needed */
    (void)fn;
}
int hal_in_callback(void) { return 0; }

/* Keys: when running a single game, keys go straight to host_frame; this is only for the launcher's scripts. */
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
    sh->hold_from = from + KEY_US; /* released for a moment first, like the other keys */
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

/* Display: two framebuffers in memory. Showing a frame advances the virtual clock by one frame. */
void *hal_display_buffer(uint32_t i) { return i < 2u ? buffers[i] : NULL; }
int hal_display_on(const void *fb)
{
    shown = fb;
    show_count++;
    return 0;
}
void hal_display_idle(int (*fn)(void)) { (void)fn; } /* reading files takes no time on the desktop, so the
                                                      * per-frame fallback is enough */

/* For tests: with GWGO_PICTURES=file, each process appends one line at its end: how many frames it showed and a hash of
 * all their pixels, in order. Two runs show the same pictures when their files are equal (tests/cli/check-draw.sh). */
static uint64_t pictures_hash = 0xCBF29CE484222325ull;
static uint32_t pictures;
static void pictures_write(void)
{
    char line[64];
    int fd = open(getenv("GWGO_PICTURES"), O_WRONLY | O_CREAT | O_APPEND, 0644);
    int n = snprintf(line, sizeof(line), "%u %016llx\n", (unsigned)pictures, (unsigned long long)pictures_hash);
    if (fd < 0 || write(fd, line, (size_t)n) != n) {
        perror("GWGO_PICTURES");
    }
    if (fd >= 0) {
        close(fd);
    }
}
static void pictures_add(const uint32_t *p)
{
    static int on = -1;
    if (on < 0) {
        on = getenv("GWGO_PICTURES") != NULL && atexit(pictures_write) == 0;
    }
    if (on == 0) {
        return;
    }
    for (size_t i = 0, n = (size_t)device.screen_width * device.screen_height; i < n; i++) {
        pictures_hash = (pictures_hash ^ p[i]) * 0x100000001B3ull;
    }
    pictures++;
}

void hal_display_show(const void *fb)
{
    shown = fb;
    pictures_add(fb);
    show_count++;
    advance(FRAME_US);
}

static const port_gpu *gpu_port;
void port_gpu_from(const port_gpu *gpu) { gpu_port = gpu; }
struct gwr_gpu_frame *hal_gpu(uint32_t *life)
{
    *life = 0;
    return gpu_port != NULL ? gpu_port->frame(life) : NULL;
}
int hal_gpu_run(void) { return gpu_port != NULL ? gpu_port->run() : -1; }
void hal_gpu_show(uint32_t x, uint32_t y)
{
    if (gpu_port != NULL) {
        gpu_port->show(x, y);
    }
    show_count++;
    advance(FRAME_US);
}
hal_gpu_result hal_gpu_done(void) { return gpu_port != NULL ? gpu_port->done() : (hal_gpu_result){0, 0, 0}; }

/* Audio output: not played in real time; after each frame, that frame's samples are taken from the mixer. */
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

/* Files: POSIX. With a card directory, all paths are under it; without one, paths are used as they are, except that
 * "@saves/..." is replaced by the save directory. */
#define SAVES "@saves" /* host.c calls save_select_dir with the same name */
#define POWERCUT_EXIT 75
static int powercut_percent = -1; /* the next save loses power when this percentage has been
                                   * written; -1: no power cut */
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
static int hal_result(int r) /* converts the sandbox's return value (a negative errno) to that of
                              * the platform interface */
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

/* Simulated power cut (the powercut command): gw_save_store writes the header first and then the data, so
 * the total bytes of this save are computed from the header, and the process ends as soon as the given
 * percentage has been written. */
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
    off_t at = lseek(fileno(fp), 0, SEEK_CUR), end = lseek(fileno(fp), 0, SEEK_END); /* fstat is not allowed in the
                                                                                      * sandbox */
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
    if (sandbox_active()) { /* a game in the sandbox does not list directories */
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
/* On the desktop the card is a directory. The capacity of the disk it is on means nothing and would make screenshots
 * of the System info page differ every time, so a fixed 32 GB card is reported. */
int hal_fs_usage(uint32_t *free_mb, uint32_t *total_mb)
{
    const char *env = getenv("GWGO_FREE_MB"); /* a full card, for tests */
    *free_mb = env != NULL ? (uint32_t)strtoul(env, NULL, 10) : 30000;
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

/* ---- Restart, crash records, game code, power ---- */

/* Restart: leaves the boot arguments in the shared state and ends this process; the parent process in launcher.c
 * starts another one (like a soft reset). */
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

/* The stack on the desktop cannot be compared with the device's (64-bit, ASan), so it is not measured. */
void hal_stack_mark(void) {}
uint32_t hal_stack_peak(void) { return 0; }

/* Crashes on the desktop are reported by ASan and the system; no crash record is kept. */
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

/* ---- Sandbox (docs/sandbox.md): the libretro core. The runtime is already in a child process of RetroArch, and
 * the sandbox is another process split off from it. Picture, sound and keys are in shared memory, so no devices
 * need to be opened. ---- */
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
int32_t hal_sandbox_online(uint32_t op, uint32_t arg)
{
    (void)op;
    (void)arg;
    return -1;
}
void *hal_sandbox_online_block(void) { return NULL; }
hal_run_times *hal_run_times_shared(void)
{
    static hal_run_times own;
    return &own;
}
#else
enum { ASK_SLEEP, ASK_ONLINE }; /* ASK_ONLINE and up: the online match (apps/online.h) */
static char sandbox_path[192];

/* What the memory shared with the sandbox holds. The game can write all of it. */
typedef struct {
    hal_run_times times;
    _Alignas(8) uint8_t online[ONLINE_BLOCK_BYTES];
} port_block;
_Static_assert(sizeof(port_block) <= SANDBOX_SHARED, "port_block must fit in the shared memory");

static int32_t sandbox_do(uint32_t op, uint32_t arg)
{
    if (op >= ASK_ONLINE) {
        return online_outside(op - ASK_ONLINE, arg);
    }
    if (op == ASK_SLEEP) {
        sandbox_pause(1);
        hal_sleep();
        sandbox_pause(0);
        return 0;
    }
    return -EACCES;
}

/* The game in the sandbox has ended. The boot arguments are in shared memory and were written by the game, so only
 * "back to the main menu", "open itself again", "buy itself" and "find opponents for itself" are accepted
 * (shell_args_from_sandbox). A game that ended without notice (a crash, or a system call that is not allowed) goes back
 * to the main menu. */
__attribute__((noreturn)) static void sandbox_ended(int status, const void *shared)
{
    (void)shared;
    int clean = WIFEXITED(status) && (WEXITSTATUS(status) == PORT_RESTART || WEXITSTATUS(status) == PORT_POWER_OFF || WEXITSTATUS(status) == PORT_EXIT);
    sh->boot_len = game_sandbox_ended(sandbox_path, sandbox_stop_clock(), clean, sh->boot_args, sizeof(sh->boot_args));
    if (clean) {
        _exit(WEXITSTATUS(status)); /* the shell is waiting for this process and only continues now */
    }
    fprintf(stderr, "port: the game ended unexpectedly (status 0x%x)\n", (unsigned)status);
    on_exit_fn(PORT_RESTART);
    abort();
}

int hal_sandbox_supported(void) { return sandbox_supported(); }
int hal_sandbox_active(void) { return sandbox_active(); }
uint32_t hal_sandbox_seconds(void) { return sandbox_seconds(); }
hal_run_times *hal_run_times_shared(void)
{
    static hal_run_times own; /* games that do not run in the sandbox */
    port_block *b = sandbox_shared();
    return b != NULL ? &b->times : &own;
}
int32_t hal_sandbox_online(uint32_t op, uint32_t arg) { return sandbox_request(ASK_ONLINE + op, arg); }
void *hal_sandbox_online_block(void) { return ((port_block *)sandbox_shared())->online; }
int hal_sandbox_judge(int (*fn)(const char *path, char *reason, uint32_t cap), const char *path, char *reason, uint32_t cap)
{
    return sandbox_judge(fn, path, reason, cap);
}
int hal_sandbox_start(const char *path, const char *id)
{
    static const sandbox_host host = {sandbox_do, loader_trial_tick, sandbox_ended};
    static char file[1100];
    uint32_t bars;
    (void)ui_net_link(&bars); /* cannot be read inside the sandbox: read it first, and use this value once inside */
    snprintf(sandbox_path, sizeof(sandbox_path), "%s", path);
    const char *real = resolve(path, file, sizeof(file));
    const sandbox_game g = {card_root, sandbox_path, real, id};
    return card_root != NULL ? sandbox_start(&g, &host, NULL) : -1;
}
int hal_sandbox_lock(void)
{
    /* The game area was writable and executable: remove execute first; after the code is loaded only the instructions
     * are executable (hal_code_ready). No threads can be started once the sandbox is locked. */
    (void)draw_threads_start();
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

/* Sleep: runs the command given with --sleep if there is one (in the libretro core this is the system's sleep
 * command, which returns only after waking up); without one, "wakes up" at once. */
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
