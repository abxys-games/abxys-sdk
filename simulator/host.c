/* Entry point and headless mode of the Host Runtime, which runs a single game. gw_api is implemented by
 * firmware/runtime/api.c (shared with the device), whose port layer on the desktop is port.c. The game is linked
 * statically with the runtime; there is no loader.
 *
 * Usage: game [--assets FILE] [--records FILE] [--save-dir DIR] [--seed N] [--heap BYTES] [--fps N] [--tier N]
 *            [--screen-mode N] [--ratios MASK] [--language CODE] [--screen WxH] [--width W]
 *            [--buttons MASK] [--match HEX] [--window [--frames N] [--shot N:FILE] [--online]]
 *   --tier: profile of the game (GW_TIER_*, classic by default); a modern-profile game also needs --width for
 *           the width of the picture.
 *   --screen-mode: screen mode (GW_SCREEN_*, pixel by default), switched before INIT.
 *   --ratios: which native ratios the game has (bits such as GWP_SCREENS_4_3 in gwp.h, 0 by default); the system
 *             chooses the one for this screen from them.
 *   --language: system language (en, zh-Hans; en by default), which the game reads with gw_language() (an option of
 *               the port layer).
 *   --match: runs as a match; the value is the bytes of gw_match in hexadecimal. In window mode the keys of this
 *            machine go to seat 0, and the other seats press nothing.
 *   --online: together with --match, an online match (gw run --online): gw sends the frames through standard input,
 *             and the keys of this machine, the state hash and the result are written to standard output (for the
 *             format see online_loop in sdl.c; without --window it runs headless and this machine presses no keys, for
 *             tests).
 *
 * Headless mode reads commands line by line from standard input and writes the replies to standard output (the game's
 * own output is redirected to standard error):
 *   step <frames> <buttons>
 *                        runs this many frames with the buttons held (GW_BUTTON_* bit mask, hexadecimal)
 *                        -> "ok <frames run so far>[ exit]"
 *   seats <frames> <buttons>...
 *                        match: runs this many frames with buttons for each seat (hexadecimal; 0x8000 means that this
 *                        seat leaves) -> the same as step
 *   match                result and state hash of the match -> "match <hash chain> <count> <result reported>
 *                        <places of the teams, separated by commas> <cleared> <score>", "ok"
 *   shot <file>          writes the picture on the screen (in pixels of the screen; if the screen is larger than the
 *                        game's picture, the picture is scaled up by an integer and centered) as raw data: one
 *                        little-endian 0x00RRGGBB per pixel (bgr0 in ffmpeg) -> "ok"
 *   record <directory>   from now on, appends the picture (as for shot) to <directory>/video.bgr0 after every frame,
 *                        and the sound of the frame (mono, 16-bit little-endian) to <directory>/audio.s16le;
 *                        record off stops -> "ok"
 *   state                state exported by the game -> one line "state <key> <data in hexadecimal>" for each item,
 *                        then a last line "ok"
 *   language <code>      switches the system language (en, zh-Hans); gw_language() returns it from then on -> "ok"
 *   powercut <percent>   the next save "loses power" when it has written this percentage of its bytes: the process
 *                        ends at once with exit code 75 -> "ok"
 *   event <event>        sends an event to the game (only SUSPEND, RESUME, LOW_BATTERY and MENU_CLOSED are accepted)
 *                        -> "ok"
 *   quit                 like leaving a game on the device: sends EXIT_REQUESTED first, then SHUTDOWN, then exits
 * On an error the reply is "err <reason>". The log goes to standard error in the format "[frame N] text". */
#define _POSIX_C_SOURCE 200809L /* fdopen, dup */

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

/* ---- State ---- */

static host_config cfg;
static port_shared shared;
static loaded_game game;
static const gw_api *api;
static int exit_requested;
static int16_t frame_audio[AUDIO_RATE / 30u + 1u]; /* sound of the frame just run */
static uint32_t frame_audio_len;
static FILE *rec_video, *rec_audio; /* while recording, the picture and the sound are appended after every frame */

#define SAVES "@saves" /* the port layer replaces this name with the save directory (--save-dir) */

/* ---- Running ---- */

int host_setup(const host_config *c)
{
    cfg = *c;
    if (cfg.save_dir == NULL) {
        cfg.save_dir = ".";
    }
    if (cfg.fps != 30) {
        cfg.fps = 60;
    }
    port_init(&shared, NULL, cfg.save_dir, 1, 0); /* host_frame gets the sound frame by frame */
    audio_start();
    memset(&game, 0, sizeof(game));
    game.header.fps = (uint8_t)cfg.fps;
    game.header.tier = (uint8_t)cfg.tier;
    game.tier = cfg.tier;
    game.entry = gw_main;
    game.heap_end = cfg.heap; /* the heap is not at a fixed address; only its size is used */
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
        game.assets_size = (uint32_t)st.st_size; /* the asset file is the asset section of the game package, counted
                                                  * from the start of the file */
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

/* Headless "draw 0|1": frames run without RENDER, as when a handheld catches up in an online match. */
static int no_render;

int host_frame_seats(const uint16_t *seats)
{
    uint64_t f = api_frames();
    exit_requested = api_frame_seats_ex(seats, no_render ? API_FRAME_NO_RENDER : 0u);
    return frame_done(f);
}

static int frame_done(uint64_t f)
{
    screen_present();
    /* Take the samples of this frame: the audio commands sent in this frame are scheduled at the beginning of this
     * part and take effect when it is mixed. */
    frame_audio_len = (uint32_t)((f + 1u) * AUDIO_RATE / cfg.fps - f * AUDIO_RATE / cfg.fps);
    port_audio(frame_audio, frame_audio_len);
    return exit_requested;
}

void host_shutdown(void)
{
    /* The same order as when a game exits on the device (stop_game in firmware/apps/game.c). */
    records_flush();
    api_event(GW_EVENT_EXIT_REQUESTED, 0);
    api_event(GW_EVENT_SHUTDOWN, 0);
    records_flush(); /* records changed while the game was running are only kept in memory; they are written to the
                      * save directory on exit */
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

/* Writes n values of 0x00RRGGBB in little-endian order (bgr0 in ffmpeg). */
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

/* Unit tests (simulator/unit.c) have their own main and do not need headless mode or the command line. */
#ifndef GW_HOST_UNIT

/* ---- Headless mode ---- */

/* --draw-log: the draw cost of every frame, 4 bytes each (gw test compares the runs with and without an effect). */
static FILE *draw_log;

static void record_frame(void)
{
    if (draw_log != NULL) {
        const uint32_t cost = api_draw_last();
        fwrite(&cost, sizeof(cost), 1, draw_log);
    }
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
    /* Starting with the next frame the game gets 1 from GW_INFO_RECORDING, and demo mode shows no hint text. */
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

/* Headless online match (gw run --online --headless, for tests): like online_loop in sdl.c, except that this machine
 * presses no keys and there is one reply per frame. */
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
    /* Replies go to the original standard output; the game's printf is redirected to standard error, so it
     * does not mix with them. */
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
        } else if (sscanf(line, "draw %u", &n) == 1) {
            no_render = n == 0;
            fprintf(reply, "ok\n");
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
                fprintf(reply, "dropped %d %s\n", dropped, dropped_key); /* exports that did not fit: gw
                                                                          * test reports an error */
            }
            if (api_device_queried()) {
                fprintf(reply, "queried\n"); /* the game asked for device capabilities: gw test has to compare the
                                              * exported state on other platforms */
            }
            if (api_language_queried()) {
                fprintf(reply, "queried language\n"); /* the game asked for the system language: gw test has to
                                                       * compare in the other languages */
            }
            fprintf(reply, "ok\n");
        } else if (strcmp(line, "stats") == 0) {
            /* The highest values since the game started: draw cost per frame (and in which frame), the budget, the
             * highest use of the heap and its total size */
            api_peak_info p;
            api_peaks(&p);
            fprintf(reply, "stats %u %u %u %u %u\n", (unsigned)p.draw, (unsigned)p.draw_frame, (unsigned)p.draw_budget,
                    (unsigned)p.heap, (unsigned)p.heap_size);
            fprintf(reply, "effects %x %u\n", (unsigned)p.effects_on, (unsigned)p.pixels);
            if (p.redrawn != 0) {
                fprintf(reply, "redrawn %u %u\n", (unsigned)p.redrawn, (unsigned)p.redrawn_frame);
            }
            if (p.hd != 0) {
                fprintf(reply, "hd %u %u %u\n", (unsigned)p.hd, (unsigned)p.hd_size, (unsigned)p.hd_reads);
            }
            const api_draw_part *part = api_draw_parts();
            for (uint32_t i = 0; i < API_DRAW_PARTS && part[i].calls != 0; i++) {
                fprintf(reply, "part\t%u\t%u\t%d\t%s\t%s\n", (unsigned)part[i].cost, (unsigned)part[i].calls, part[i].blended, part[i].what,
                        part[i].asset);
            }
            fprintf(reply, "ok\n");
        } else if (strcmp(line, "sounds") == 0) {
            /* The sounds the game has played since the last query: one line "sound <channel> <asset name>" for each,
             * cleared after reporting */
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
            port_option("--language", line + 9); /* gw_language() returns it from then on (the language
                                                  * command of test scripts) */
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
        } else if (strcmp(a, "--draw-log") == 0) {
            draw_log = fopen(v, "ab"); /* appended to, so that it goes on when gw test starts the game again */
            if (draw_log == NULL) {
                fprintf(stderr, "cannot write %s\n", v);
                return 2;
            }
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
