/* The only implementation of gw_api, shared by the device and the Host Runtime (whose port layer is
 * simulator/port.c), so both behave the same.
 * Graphics are drawn into the back buffer of the screen with the renderer in sdk/src/core; assets are read from the
 * game package by offset, and images and sound effects are cached in the game's heap when they are first used
 * (counted as HEAP_COST); music is streamed from the game package; save data is in /saves/<game id>/.
 * Audio commands sent in frame f are scheduled at sample f * 22050 / fps (counted from the start of the game), so as
 * long as no frame is dropped, the device and the desktop sound the same sample by sample. */
#ifndef GWGO_API_H
#define GWGO_API_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw_render.h"
#include "runtime/loader.h"

#define API_MAX_ASSETS 1024u /* The asset directory is in system memory; this is the maximum number of entries */

/* Prepare the function table for the loaded game g (from path): open the game package, read the asset directory, set
 * up the heap, choose the save directory, start audio.
 * If the game has no asset section (g->assets_size is 0), path is not opened. canvas is the canvas to draw on (as
 * returned by screen_init); it is reset to the default palette and a clip rectangle of the whole screen. Returns NULL
 * on failure, with the reason in g->reason. */
const gw_api *api_start(loaded_game *g, const char *path, gwr_canvas *canvas, uint32_t seed);
/* Map physical buttons to logical buttons (GW_BUTTON_*). */
uint32_t api_buttons(void);
/* Run one frame: update the input from buttons (logical buttons), UPDATE, RENDER, add one to the frame count, refill
 * the music. Returns whether the game requested to exit. */
int api_frame(uint32_t buttons);
/* Match (docs/netplay.md): call it after api_start and before INIT is sent, and this run is a match: during it save
 * data reads as empty and writes are not stored, no records are accepted, and START is not passed to the game.
 * Returns the function table to use from then on (not the same as the one api_start returned). */
const gw_api *api_match_start(const gw_match *m);
/* Run one frame with the buttons of each seat (m.seats entries; in single player only in[0] is used). If the value of
 * a human player's seat has API_SEAT_LEFT, that seat leaves starting with this frame: the system first sends
 * GW_EVENT_SEAT_LEFT and then runs the frame. The return value is the same as for api_frame. */
#define API_SEAT_LEFT 0x8000u
int api_frame_seats(const uint16_t *in);
/* Like api_frame_seats; flags is a combination of the values below (for online matches, which compute ahead locally
 * and catch up, docs/netplay.md):
 * API_FRAME_NO_RENDER does only UPDATE and no RENDER (to run several frames within one displayed frame and draw only
 * the last state; call api_render afterwards);
 * API_FRAME_QUIET marks a frame that is recomputed after a rollback and has already been played once: sound and
 * rumble commands are not sent, but the bookkeeping for sound goes on as usual. */
#define API_FRAME_NO_RENDER 1u
#define API_FRAME_QUIET     2u
int api_frame_seats_ex(const uint16_t *in, uint32_t flags);
/* RENDER the frame that was computed last (with the same frame number as in run_frame). */
void api_render(void);
/* Snapshot for recomputing after a rollback: the whole state of the game between two frames (all memory of the
 * game region that was ever used plus the parts of the system that take part in game logic). api_snapshot_size is what
 * a snapshot takes now: it grows when the game uses more of its heap than ever before, up to api_snapshot_max. 0 means
 * that this platform does not support it (the desktop, where game and system are linked statically).
 * load goes back to the state at the time of saving, and the frames after it can be computed from there without
 * sending sound commands. */
uint32_t api_snapshot_size(void);
uint32_t api_snapshot_max(void);
void api_snapshot_save(void *buf);
void api_snapshot_load(const void *buf);
/* The state hash chain in the snapshot (count, chain) and the result reported by the game: if there is one, it is
 * written to res and 1 is returned. */
int api_snapshot_match(const void *buf, uint32_t *count, uint32_t *chain, gw_match_result *res);
/* Version of the parts of the system that take part in game logic (random numbers, the calculation of sound positions
 * and so on): increase it whenever they change. Online play only brings together handhelds with the same version
 * (docs/netplay.md; the same as onlineLogic in tools/cli/online.go of gw on the desktop). */
#define API_LOGIC_VERSION 1u
/* "Online play" in the start menu (ABI 2.15): if the game requested it, returns the index of the mode in the online
 * section, otherwise -1. */
int32_t api_online_request(void);
/* Whether online play is available now (GW_ONLINE_*): a weak definition that returns GW_ONLINE_NONE; when the store
 * module is compiled in, its version is linked. */
uint32_t api_online_status(void);
/* If the game has reported a result (end of gw_match_api), writes it to out and returns 1. */
int api_match_result(gw_match_result *out);
/* Hash chain of the states handed over by the game (once every 30 frames, see check of gw_match_api) and how many
 * were computed. The devices agree only if it is the same on all of them. */
uint32_t api_match_check(uint32_t *count);
/* Send an event (INIT, EXIT_REQUESTED and so on) to the game and return the game's return value. */
int32_t api_event(gw_event ev, uint32_t arg);
/* Switch the screen mode (gw_api.h, "Screen modes"): call it between two frames (at the start of the game,
 * after the system menu closes). Returns the actual mode; the logical size of the screen (gw_width,
 * gw_height) changes with it. */
uint32_t api_screen_mode(uint32_t mode);
/* Call it after the system volume has changed: master volume = game volume * system volume / 255. */
void api_system_volume_changed(void);
/* Stop the sound and rumble of the game and close the game package. */
void api_stop(void);
/* Stop the rumble of the game at once (before the system menu opens or the device goes to sleep). When the game calls
 * gw_rumble again later, it rumbles as usual. */
void api_rumble_stop(void);
uint32_t api_frames(void);
/* Draw cost of the frame that has just finished (the same as GW_INFO_DRAW_LAST), used for logging slow frames. */
uint32_t api_draw_last(void);
/* After each frame of a game that is played (not a replay): how long the update and the drawing took, in microseconds.
 * Lowers GW_INFO_DRAW_BUDGET when it takes too long (runtime/pace.h). api_pace_budget is what it is now, for 60 frames
 * per second; 0 when it cannot change. */
void api_pace(uint32_t work);
uint32_t api_pace_budget(void);
/* Microseconds spent in each part of the frame that has just finished: update and render of the game, and refilling
 * the music stream (reading the card). */
typedef struct api_frame_times {
    uint32_t update, render, music;
    uint32_t gpu; /* the part of render that another process took to pass the frame on to the GPU */
} api_frame_times;
void api_last_frame_times(api_frame_times *out);
/* Hash of the state exported by the game: in the byte order of the keys, each key, a 0 byte, the 4-byte little-endian
 * length and the data are added to a CRC-32.
 * gw replay uses the same algorithm on the desktop. */
uint32_t api_state_hash(void);
/* The i-th item of the state exported by the game (in the order of export); returns 0 if i is out of range. */
int api_state(uint32_t i, const char **key, const uint8_t **data, uint32_t *len);
/* How many exports were dropped because they did not fit; *first is the first key that was dropped (limits: 256
 * keys, 16 KB in total). */
int api_state_dropped(const char **first);
/* Highest use of each resource since the game started: draw cost per frame (and the frame it happened in), heap, HD memory (0 on
 * devices without it) and stack (devices only, 0 on the desktop). */
typedef struct api_peak_info {
    uint32_t draw, draw_frame, draw_budget;
    uint32_t effects_on; /* one bit for each declared effect that is on now */
    uint32_t pixels;     /* physical pixels of the picture of the game: one layer (gw_effect_list in gw_api.h) */
    uint32_t redrawn, redrawn_frame; /* how often in one frame a large canvas that was already on the screen was drawn on again (only on the desktop) */
    uint32_t heap, heap_size;
    uint32_t hd, hd_size, hd_reads; /* hd_reads: how many times an HD image was read from the package */
    uint32_t stack, stack_limit;
} api_peak_info;
void api_peaks(api_peak_info *out);
#if HAL_DRAW_PARTS
/* How much each way of drawing and each asset cost in the frame with the highest draw cost (not sorted; entries with
 * calls 0 are empty). Only on the desktop. */
#define API_DRAW_PARTS 48u
typedef struct api_draw_part {
    const char *what, *asset; /* way of drawing; asset name, an empty string if there is none */
    uint32_t calls, cost;
    int blended; /* drawn with blending (translucent, brighten, multiply) */
} api_draw_part;
const api_draw_part *api_draw_parts(void);
#endif
/* The i-th sound that the game played recently: asset name and channel (8 is music); returns 0 if i is out of range.
 * api_sounds_clear clears this log.
 * Tests use it to check whether a certain sound was played within a period of time. */
int api_sound(uint32_t i, const char **name, uint32_t *voice);
void api_sounds_clear(void);
/* Whether the game has queried anything that differs between devices since it started (buttons_available and info
 * in the sys sub-table). */
int api_device_queried(void);
/* The game asked for the system language (GW_INFO_LANGUAGE): gw test has to compare the exported state in
 * the other languages too. */
int api_language_queried(void);
/* Start and stop recording a promotional video (GW_INFO_RECORDING). Only called by headless
 * recording in the Host Runtime. */
void api_set_recording(int on);
/* Write the state exported by the game to the log: one line "state <key> <data in hexadecimal>" for each item (the
 * data can be 0 bytes long), then a last line "end of state". */
void api_dump_state(void);

#endif
