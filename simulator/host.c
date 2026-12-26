/* Host Runtime 运行单个游戏的入口和无头模式。gw_api 的实现是 firmware/runtime/api.c（与设备共用），
 * 它在桌面上的移植层是 port.c；游戏与运行时静态链接，没有加载器。
 *
 * 用法：game [--assets FILE] [--records FILE] [--save-dir DIR] [--seed N] [--heap BYTES] [--fps N] [--tier N] [--screen-mode N] [--ratios MASK] [--language CODE] [--screen WxH] [--width W]
 *            [--buttons MASK] [--match HEX] [--window [--frames N] [--shot N:FILE] [--online]]
 *   --tier：游戏的档位（GW_TIER_*，默认经典档）；现代档的游戏要同时用 --width 给出画面宽度。
 *   --screen-mode：画面模式（GW_SCREEN_*，默认像素），在 INIT 之前换好。
 *   --ratios：游戏做了哪几档原生（gwp.h 的 GWP_SCREENS_4_3 等的位，默认 0），系统在里面选这块屏用的一档。
 *   --language：系统的语言（en、zh-Hans，默认 en），游戏用 gw_language() 读到（移植层的选项）。
 *   --match：按对局运行，值是 gw_match 的字节（十六进制）；窗口模式下本机的按键给 0 号席位，其余席位不按。
 *   --online：和 --match 一起，联网对局（gw run --online）：帧由 gw 从标准输入给，本机的按键、状态哈希和结果
 *             写到标准输出（格式见 sdl.c 的 online_loop；不加 --window 时无头，本机不按键，测试用）。
 *
 * 无头模式从标准输入逐行读命令，回复写到标准输出（游戏自己的输出被改到标准错误）：
 *   step <帧数> <按键>   按住按键（GW_BUTTON_* 位掩码，十六进制）运行若干帧 → "ok <已运行帧数>[ exit]"
 *   seats <帧数> <按键>... 对局：按席位给按键（十六进制，0x8000 是这个席位离开）运行若干帧 → 同 step
 *   match                对局的结果和状态哈希 → "match <哈希链> <次数> <报了结果吗> <各队名次，逗号分开> <通关> <分数>"、"ok"
 *   shot <文件>          把屏幕上的画面（屏幕的像素数，比游戏画面大时游戏画面整数放大后居中）写成原始数据：
 *                        每像素一个小端的 0x00RRGGBB（ffmpeg 的 bgr0）→ "ok"
 *   record <目录>        之后每运行一帧，把画面（同 shot）追加到 <目录>/video.bgr0，这一帧的声音（单声道 16 位小端）
 *                        追加到 <目录>/audio.s16le；record off 停止 → "ok"
 *   state                游戏导出的状态 → 每项一行 "state <key> <十六进制数据>"，最后一行 "ok"
 *   language <短码>      换系统的语言（en、zh-Hans），之后 gw_language() 返回它 → "ok"
 *   powercut <百分比>     下一次存档只写进这么多字节就“断电”：进程立即以退出码 75 结束 → "ok"
 *   event <事件>         向游戏发送一个事件（只接受 SUSPEND、RESUME、LOW_BATTERY、MENU_CLOSED）→ "ok"
 *   quit                 和设备退出游戏一样，先发 EXIT_REQUESTED 再发 SHUTDOWN，然后退出
 * 出错时回复 "err <原因>"。日志写到标准错误，格式是 "[frame N] 文本"。 */
#define _POSIX_C_SOURCE 200809L /* fdopen、dup */

#include "host.h"

#include "gw/gwa.h"
#include "hal/hal.h"
#include "port.h"
#include "runtime/api.h"
#include "runtime/records.h"
#include "services/audio.h"
#include "services/log.h"
#include "services/save.h"
#include "services/screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- 状态 ---- */

static host_config cfg;
static port_shared shared;
static loaded_game game;
static const gw_api *api;
static int exit_requested;
static int16_t frame_audio[AUDIO_RATE / 30u + 1u]; /* 刚运行的那一帧的声音 */
static uint32_t frame_audio_len;
static FILE *rec_video, *rec_audio; /* record 打开时，每运行一帧追加画面和声音 */

#define SAVES "@saves" /* 移植层把这个名字换成存档目录（--save-dir） */

/* ---- 运行 ---- */

int host_setup(const host_config *c)
{
    cfg = *c;
    if (cfg.save_dir == NULL) {
        cfg.save_dir = ".";
    }
    if (cfg.fps != 30) {
        cfg.fps = 60;
    }
    port_init(&shared, NULL, cfg.save_dir, 1, 0); /* 声音由 host_frame 按帧取 */
    audio_start();
    memset(&game, 0, sizeof(game));
    game.header.fps = (uint8_t)cfg.fps;
    game.header.tier = (uint8_t)cfg.tier;
    game.tier = cfg.tier;
    game.entry = gw_main;
    game.heap_end = cfg.heap; /* 堆不在固定的地址上，只用到大小 */
    if (cfg.assets != NULL) {
        struct stat st;
        if (stat(cfg.assets, &st) != 0) {
            fprintf(stderr, "cannot open assets %s\n", cfg.assets);
            return -1;
        }
        if (st.st_size < (off_t)sizeof(gwa_dir)) {
            fprintf(stderr, "invalid assets file %s\n", cfg.assets);
            return -1;
        }
        game.assets_size = (uint32_t)st.st_size; /* 资源文件就是游戏包的资源段，从文件开头算起 */
    }
    gwr_canvas *canvas = screen_game(cfg.tier, cfg.ratios);
    if (canvas == NULL) {
        fprintf(stderr, "this device cannot run tier %u games (modern games need --width)\n", (unsigned)cfg.tier);
        return -1;
    }
    api = api_start(&game, cfg.assets, canvas, cfg.seed);
    if (api == NULL) {
        fprintf(stderr, "invalid assets file %s: %s\n", cfg.assets, game.reason);
        return -1;
    }
    if (cfg.match != NULL) {
        api = api_match_start(cfg.match);
    }
    if (cfg.records != NULL) {
        struct stat st;
        if (stat(cfg.records, &st) != 0 || records_start(cfg.records, 0, (uint32_t)st.st_size, cfg.fps) != 0) {
            fprintf(stderr, "invalid records file %s\n", cfg.records);
            return -1;
        }
    }
    exit_requested = 0;
    if (cfg.screen_mode != GW_SCREEN_PIXEL) {
        uint32_t m = api_screen_mode(cfg.screen_mode);
        log_printf("game: screen mode %s\n", m == GW_SCREEN_NATIVE ? "native" : m == GW_SCREEN_HD ? "hd" : "pixel");
    }
    return save_select_dir(SAVES);
}

const gw_api *host_api(void) { return api; }

int host_init(const host_config *c)
{
    if (host_setup(c) != 0) {
        return -1;
    }
    int32_t rc = api_event(GW_EVENT_INIT, 0);
    if (rc != 0) {
        fprintf(stderr, "game INIT returned %d\n", (int)rc);
        return -1;
    }
    return 0;
}

static int frame_done(uint64_t f);

int host_frame(uint32_t buttons)
{
    uint16_t seats[GW_MAX_SEATS] = {(uint16_t)buttons};
    return host_frame_seats(seats);
}

uint32_t host_match_check(uint32_t *count)
{
    return api_match_check(count);
}

int host_match_result(gw_match_result *out)
{
    return api_match_result(out);
}

int host_frame_seats(const uint16_t *seats)
{
    uint64_t f = api_frames();
    exit_requested = api_frame_seats(seats);
    return frame_done(f);
}

static int frame_done(uint64_t f)
{
    screen_present();
    /* 取走这一帧的采样：本帧发出的音频命令排在这一段的开头，混音时生效。 */
    frame_audio_len = (uint32_t)((f + 1u) * AUDIO_RATE / cfg.fps - f * AUDIO_RATE / cfg.fps);
    port_audio(frame_audio, frame_audio_len);
    return exit_requested;
}

void host_shutdown(void)
{
    /* 与设备退出游戏的顺序相同（firmware/apps/game.c 的 finish）。 */
    records_flush();
    api_event(GW_EVENT_EXIT_REQUESTED, 0);
    api_event(GW_EVENT_SHUTDOWN, 0);
    records_flush(); /* 游戏运行中改的纪录只记在内存里，退出时写进存档目录 */
}
uint32_t host_frames(void) { return api_frames(); }
uint32_t host_width(void) { return hal_device_info()->screen_width; }
uint32_t host_height(void) { return hal_device_info()->screen_height; }
const uint32_t *host_framebuffer(void) { return port_shown(); }

void host_audio(int16_t *out, uint32_t n)
{
    uint32_t k = n < frame_audio_len ? n : frame_audio_len;
    memcpy(out, frame_audio, k * sizeof(int16_t));
    memset(out + k, 0, (n - k) * sizeof(int16_t));
}

/* n 个 0x00RRGGBB 按小端写出（ffmpeg 的 bgr0）。 */
static int write_pixels(FILE *f, const uint32_t *px, uint32_t n)
{
    static uint8_t buf[4 * 1024];
    uint32_t k = 0;
    int ok = 1;
    for (uint32_t i = 0; i < n; i++) {
        buf[k++] = (uint8_t)px[i];
        buf[k++] = (uint8_t)(px[i] >> 8);
        buf[k++] = (uint8_t)(px[i] >> 16);
        buf[k++] = 0;
        if (k == sizeof(buf) || i + 1u == n) {
            ok &= fwrite(buf, 1, k, f) == k;
            k = 0;
        }
    }
    return ok;
}

int host_write_frame(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return -1;
    }
    int ok = write_pixels(f, port_shown(), host_width() * host_height());
    return fclose(f) == 0 && ok ? 0 : -1;
}

/* 单元测试（simulator/unit.c）有自己的 main，不要无头模式和命令行。 */
#ifndef GW_HOST_UNIT

/* ---- 无头模式 ---- */

static void record_frame(void)
{
    if (rec_video == NULL) {
        return;
    }
    write_pixels(rec_video, port_shown(), host_width() * host_height());
    for (uint32_t i = 0; i < frame_audio_len; i++) {
        uint8_t b[2] = {(uint8_t)((uint16_t)frame_audio[i] & 0xFF), (uint8_t)((uint16_t)frame_audio[i] >> 8)};
        fwrite(b, 1, 2, rec_audio);
    }
}

static int record_stop(void)
{
    int err = 0;
    if (rec_video != NULL) {
        err |= fclose(rec_video) != 0;
    }
    if (rec_audio != NULL) {
        err |= fclose(rec_audio) != 0;
    }
    rec_video = rec_audio = NULL;
    api_set_recording(0);
    return err ? -1 : 0;
}

static int record_start(const char *dir)
{
    char path[2048];
    record_stop();
    snprintf(path, sizeof(path), "%s/video.bgr0", dir);
    rec_video = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/audio.s16le", dir);
    rec_audio = fopen(path, "wb");
    if (rec_video == NULL || rec_audio == NULL) {
        record_stop();
        return -1;
    }
    /* 从下一帧起游戏查 GW_INFO_RECORDING 得到 1，演示模式不画提示字样。 */
    api_set_recording(1);
    return 0;
}

void host_online_report(FILE *out, uint32_t *last_count)
{
    uint32_t count, chain = host_match_check(&count);
    if (count != *last_count) {
        *last_count = count;
        fprintf(out, "c %u %08x\n", (unsigned)count, (unsigned)chain);
    }
    gw_match_result r;
    if (host_match_result(&r)) {
        const uint8_t *b = (const uint8_t *)&r;
        fprintf(out, "r ");
        for (size_t i = 0; i < sizeof(r); i++) {
            fprintf(out, "%02x", b[i]);
        }
        fprintf(out, "\n");
    }
    fflush(out);
}

/* 无头的联网对局（gw run --online --headless，测试用）：同 sdl.c 的 online_loop，只是本机不按键、一帧一回。 */
static int online_headless(const host_config *c)
{
    FILE *reply = fdopen(dup(1), "w");
    if (reply == NULL || dup2(2, 1) < 0) {
        return 3;
    }
    uint32_t last_count = 0;
    char line[256];
    fprintf(reply, "k 0\n");
    fflush(reply);
    while (fgets(line, sizeof(line), stdin) != NULL && line[0] != 'q') {
        if (line[0] != 'f') {
            continue;
        }
        uint16_t seats[GW_MAX_SEATS] = {0};
        char *p = line + 1;
        for (uint32_t s = 0; s < c->match->seats && s < GW_MAX_SEATS; s++) {
            seats[s] = (uint16_t)strtoul(p, &p, 16);
        }
        (void)host_frame_seats(seats);
        fprintf(reply, "k 0\n");
        host_online_report(reply, &last_count);
    }
    host_shutdown();
    return 0;
}

static int headless(void)
{
    /* 回复走原来的标准输出；游戏的 printf 改到标准错误，不会混进回复。 */
    FILE *reply = fdopen(dup(1), "w");
    if (reply == NULL || dup2(2, 1) < 0) {
        return 3;
    }
    char line[2048];
    while (fgets(line, sizeof(line), stdin) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        unsigned n, b;
        if (sscanf(line, "step %u %x", &n, &b) == 2) {
            int ex = exit_requested;
            for (unsigned i = 0; i < n && !ex; i++) {
                ex = host_frame(b);
                record_frame();
            }
            fprintf(reply, "ok %u%s\n", api_frames(), ex ? " exit" : "");
        } else if (strncmp(line, "seats ", 6) == 0) {
            uint16_t seats[GW_MAX_SEATS] = {0};
            char *p = line + 6, *end;
            n = (unsigned)strtoul(p, &end, 10);
            for (uint32_t s = 0; s < GW_MAX_SEATS && end != p; s++) {
                p = end;
                seats[s] = (uint16_t)strtoul(p, &end, 16);
            }
            int ex = exit_requested;
            for (unsigned i = 0; i < n && !ex; i++) {
                ex = host_frame_seats(seats);
                record_frame();
            }
            fprintf(reply, "ok %u%s\n", api_frames(), ex ? " exit" : "");
        } else if (strcmp(line, "match") == 0) {
            gw_match_result r;
            uint32_t count, chain = api_match_check(&count);
            int ended = api_match_result(&r);
            fprintf(reply, "match %08x %u %d %u,%u,%u,%u %u %d\nok\n", (unsigned)chain, (unsigned)count, ended,
                    ended ? r.place[0] : 0u, ended ? r.place[1] : 0u, ended ? r.place[2] : 0u, ended ? r.place[3] : 0u,
                    ended ? (unsigned)r.cleared : 0u, ended ? (int)r.score : 0);
        } else if (strncmp(line, "shot ", 5) == 0) {
            if (host_write_frame(line + 5) == 0) {
                fprintf(reply, "ok\n");
            } else {
                fprintf(reply, "err cannot write %s\n", line + 5);
            }
        } else if (strcmp(line, "record off") == 0) {
            if (record_stop() == 0) {
                fprintf(reply, "ok\n");
            } else {
                fprintf(reply, "err cannot finish the recording\n");
            }
        } else if (strncmp(line, "record ", 7) == 0) {
            if (record_start(line + 7) == 0) {
                fprintf(reply, "ok\n");
            } else {
                fprintf(reply, "err cannot write the recording to %s\n", line + 7);
            }
        } else if (strcmp(line, "state") == 0) {
            const char *key;
            const uint8_t *data;
            uint32_t len;
            for (uint32_t i = 0; api_state(i, &key, &data, &len); i++) {
                fprintf(reply, "state %s ", key);
                for (uint32_t j = 0; j < len; j++) {
                    fprintf(reply, "%02x", data[j]);
                }
                fputc('\n', reply);
            }
            const char *dropped_key;
            int dropped = api_state_dropped(&dropped_key);
            if (dropped > 0) {
                fprintf(reply, "dropped %d %s\n", dropped, dropped_key); /* 放不下的导出：gw test 报错 */
            }
            if (api_device_queried()) {
                fprintf(reply, "queried\n"); /* 游戏问过设备的能力：gw test 要在其他平台上核对导出的状态 */
            }
            if (api_language_queried()) {
                fprintf(reply, "queried language\n"); /* 游戏问过系统语言：gw test 要在其他语言下核对 */
            }
            fprintf(reply, "ok\n");
        } else if (strcmp(line, "stats") == 0) {
            /* 游戏启动以来各项的最高值：每帧绘制量（第几帧）、预算，堆的最高占用和总量 */
            api_peak_info p;
            api_peaks(&p);
            fprintf(reply, "stats %u %u %u %u %u\n", (unsigned)p.draw, (unsigned)p.draw_frame, (unsigned)p.draw_budget,
                    (unsigned)p.heap, (unsigned)p.heap_size);
            const api_draw_part *part = api_draw_parts();
            for (uint32_t i = 0; i < API_DRAW_PARTS && part[i].calls != 0; i++) {
                fprintf(reply, "part\t%u\t%u\t%d\t%s\t%s\n", (unsigned)part[i].cost, (unsigned)part[i].calls, part[i].blended, part[i].what,
                        part[i].asset);
            }
            fprintf(reply, "ok\n");
        } else if (strcmp(line, "sounds") == 0) {
            /* 上次问过之后游戏播放的声音：每条 "sound <声道> <资源名>"，报完清空 */
            const char *name;
            uint32_t voice;
            for (uint32_t i = 0; api_sound(i, &name, &voice); i++) {
                fprintf(reply, "sound %u %s\n", (unsigned)voice, name);
            }
            api_sounds_clear();
            fprintf(reply, "ok\n");
        } else if (sscanf(line, "event %u", &n) == 1) {
            if (n == GW_EVENT_SUSPEND || n == GW_EVENT_RESUME || n == GW_EVENT_LOW_BATTERY || n == GW_EVENT_MENU_CLOSED) {
                api_event((gw_event)n, 0);
                fprintf(reply, "ok\n");
            } else {
                fprintf(reply, "err event %u cannot be sent this way\n", n);
            }
        } else if (strncmp(line, "language ", 9) == 0) {
            port_option("--language", line + 9); /* 之后 gw_language() 返回它（测试脚本的 language 命令） */
            fprintf(reply, "ok\n");
        } else if (sscanf(line, "powercut %u", &n) == 1 && n < 100) {
            port_powercut((int)n);
            fprintf(reply, "ok\n");
        } else if (strcmp(line, "quit") == 0) {
            break;
        } else {
            fprintf(reply, "err unknown command: %s\n", line);
        }
        fflush(reply);
    }
    record_stop();
    host_shutdown();
    fclose(reply);
    return 0;
}

int main(int argc, char **argv)
{
    host_config c = {NULL, ".", 1, 256 * 1024, 60};
    int window = 0;
    uint32_t max_frames = 0, shot_frame = 0;
    const char *shot_path = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--window") == 0) {
            window = 1;
            continue;
        }
        if (strcmp(a, "--online") == 0) {
            c.online = 1;
            continue;
        }
        if (v == NULL) {
            fprintf(stderr, "missing value for %s\n", a);
            return 2;
        }
        i++;
        if (port_option(a, v)) {
            continue;
        }
        if (strcmp(a, "--assets") == 0) {
            c.assets = v;
        } else if (strcmp(a, "--records") == 0) {
            c.records = v;
        } else if (strcmp(a, "--match") == 0) {
            static gw_match m;
            uint8_t *b = (uint8_t *)&m;
            size_t len = strlen(v);
            if (len != 2u * sizeof(m)) {
                fprintf(stderr, "--match needs %u hex bytes\n", (unsigned)sizeof(m));
                return 2;
            }
            for (size_t k = 0; k < sizeof(m); k++) {
                char hex[3] = {v[2 * k], v[2 * k + 1], 0};
                b[k] = (uint8_t)strtoul(hex, NULL, 16);
            }
            c.match = &m;
        } else if (strcmp(a, "--save-dir") == 0) {
            c.save_dir = v;
        } else if (strcmp(a, "--seed") == 0) {
            c.seed = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--heap") == 0) {
            c.heap = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--fps") == 0) {
            c.fps = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--tier") == 0) {
            c.tier = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--screen-mode") == 0) {
            c.screen_mode = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--ratios") == 0) {
            c.ratios = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--frames") == 0) {
            max_frames = (uint32_t)strtoul(v, NULL, 0);
        } else if (strcmp(a, "--shot") == 0) {
            char *colon = strchr(v, ':');
            if (colon == NULL) {
                fprintf(stderr, "--shot needs N:FILE\n");
                return 2;
            }
            shot_frame = (uint32_t)strtoul(v, NULL, 0);
            shot_path = colon + 1;
        } else {
            fprintf(stderr, "unknown option %s\n", a);
            return 2;
        }
    }
    if (window) {
#ifdef GW_HOST_SDL
        return host_window_main(&c, max_frames, shot_frame, shot_path);
#else
        (void)max_frames;
        (void)shot_frame;
        (void)shot_path;
        fprintf(stderr, "this build has no window support\n");
        return 2;
#endif
    }
    if (host_init(&c) != 0) {
        return 1;
    }
    if (c.online && c.match != NULL) {
        return online_headless(&c);
    }
    return headless();
}

#endif /* GW_HOST_UNIT */
