/* Binary format of .gwr input recordings (format version 3): the game, the seed, the save data at the start, the
 * buttons of every frame and the events the system sent to the game; for a match also the match information and the
 * buttons of every seat.
 * In developer mode, a device records every run of a game to /system/replays/last.gwr; gw replay replays it on the
 * desktop, and gw replay --emu replays it in gwemu.
 * All integers are little-endian, and the layout is the same on the desktop and on devices. See docs/sdk-and-abi.md.
 *
 * The file contains, in this order:
 *   gwr_header
 *   if flags has GWR_FLAG_MATCH: gw_match (gw_api.h, sizeof(gw_match) bytes); the recording is a match
 *     (docs/netplay.md)
 *   a snapshot of the save data, save_bytes bytes: a number of gwr_save, each followed directly by len bytes of data
 *     and then zeros up to 4-byte alignment (a match does not read save data, so it is 0)
 *   two bytes per frame: the logical buttons of that frame (GW_BUTTON_* bit mask, uint16_t); a match has gw_match.seats
 *     of them per frame, in seat order. If the value of a seat has GWR_SEAT_LEFT, that seat has left from this frame on
 *     (it is set in every later frame too), and in a replay the system sends GW_EVENT_SEAT_LEFT before this frame
 *   if flags has GWR_FLAG_EVENTS: the number of events in 4 bytes, then that many gwr_event (ordered by frame number)
 * If the power fails during recording, frames is GWR_FRAMES_UNKNOWN; the number of frames then follows from the file
 * length, and there is no event table. */
#ifndef GW_GWR_H
#define GW_GWR_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

#define GWR_MAGIC          0x50525747u /* "GWRP" */
#define GWR_FORMAT         3u
#define GWR_FRAMES_UNKNOWN 0xFFFFFFFFu
#define GWR_FLAG_SAVES_INCOMPLETE 1u   /* Some save data was too large for the snapshot; the replay may give different
                                        * results */
#define GWR_FLAG_EVENTS           2u   /* An event table follows the frame data */
#define GWR_FLAG_EVENTS_INCOMPLETE 4u  /* There were too many events and the later ones were not recorded; the replay
                                        * may give different results */
#define GWR_FLAG_MATCH            8u   /* Match: gw_match follows the file header, and every frame is recorded per
                                        * seat */
#define GWR_MAX_EVENTS            64u  /* The maximum number of events a device records in one run */
#define GWR_SEAT_LEFT        0x8000u   /* In the buttons of a match: this seat has left */

typedef struct gwr_header {
    uint32_t magic;          /* GWR_MAGIC */
    uint16_t format;         /* GWR_FORMAT */
    uint16_t header_size;    /* sizeof(gwr_header) */
    char     game_id[64];    /* Same as the id of the game package, padded with NUL */
    uint16_t game_version[3];
    uint8_t  fps;
    uint8_t  flags;          /* GWR_FLAG_* */
    uint32_t seed;           /* gw->time->seed() */
    uint32_t save_bytes;     /* Number of bytes of the save data snapshot */
    uint32_t frames;         /* Number of frames; GWR_FRAMES_UNKNOWN if not known */
    uint32_t day;            /* gw->records->today(): the date of the daily run, 0 if not known */
} gwr_header;

/* One slot in the save data snapshot: the valid data in this slot when the game started. */
typedef struct gwr_save {
    uint32_t slot;
    uint32_t len;
} gwr_save;

/* One event: before running frame number frame (counted from 0), the system sent event to the game
 * (GW_EVENT_MENU_CLOSED or GW_EVENT_RESUME). */
typedef struct gwr_event {
    uint32_t frame;
    uint32_t event;
} gwr_event;

GW_STATIC_ASSERT(sizeof(gwr_header) == 96, "gwr_header layout");
GW_STATIC_ASSERT(sizeof(gwr_event) == 8, "gwr_event layout");
GW_STATIC_ASSERT(offsetof(gwr_header, seed) == 80, "gwr_header.seed offset");
GW_STATIC_ASSERT(sizeof(gwr_save) == 8, "gwr_save layout");

GW_EXTERN_C_END

#endif
