/* Records: a game's personal bests and achievements (gw_records_api in gw_api.h; the rules are in docs/records.md).
 * The declarations come from the records section of the game package (gwp_records in gwp.h). Personal bests and
 * achievements are kept in slot 4 of the current save directory and read only when first needed, so they are also
 * right when a replay of a recording has switched the save directory. Slot 4 goes into recordings and is backed up
 * and deleted just like the game's own save data. */
#ifndef GWGO_RECORDS_H
#define GWGO_RECORDS_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw/gwp.h"

#define RECORDS_SLOT 4u /* the slot in the save directory that belongs to the system; the game's storage
                         * cannot read or write it */

/* Called when the game changes: reads the records section at offset in path (size 0 means the game declares none).
 * fps is used to show frame counts as time.
 * When the section is incomplete, logs a line, treats it as not declared and returns -1. */
int records_start(const char *path, uint32_t offset, uint32_t size, uint32_t fps);

/* Writes changed records to the card (on leaving the game, opening the system menu, going to sleep, and before changing
 * games). While the game runs, changes are only kept in memory, so that writing the card does not stall that frame. */
void records_flush(void);

/* Called when replaying a recording: scores and achievements of this launch are not reported to the service. The next
 * records_start turns reporting back on. */
void records_silence(void);

/* The date of the daily run (gw_records_api.today): taken from hal_utc_day() in records_start and stored in
 * recordings; a replay sets it to the recorded one. */
uint32_t records_today(void);
void records_set_today(uint32_t day);

/* Handhelds that can go online implement these two to report scores and achievements to the service (policy.c in
 * modules/store, docs/device-api.md); by default they do nothing (weak definitions). path is the game package, score
 * is any run within the valid range (not only a new personal best), achievement is a newly unlocked one. */
void records_scored(const char *path, const char *mode, int32_t score);
void records_achieved(const char *path, const char *achievement);

extern const gw_records_api records_api;

/* ---- Leaderboards, provided by handhelds that can go online (policy.c in modules/store, docs/device-api.md) ---- */

/* The leaderboard summary of a mode for the current balance version (from the last sync, or returned by a report
 * during this launch), plus the rival. */
typedef struct records_board {
    uint8_t has_record, has_best, has_rival;
    int32_t record;                     /* the world record */
    int32_t best;                       /* the account's personal best (the best across its handhelds) */
    int32_t rival;                      /* the rival's personal best now */
    uint32_t rank, players;             /* rank on the world board (0: no score yet) and number of players */
    uint32_t today_rank, today_players; /* today's board */
    uint32_t rival_avatar;              /* pixel avatar seed of the rival */
    char rival_name[48];
    uint32_t reported;                  /* how many report results for this board arrived during this launch: when it
                                         * changes, another run has been reported */
    /* The challenge the account is in for this mode (docs/device-api.md); none when has_room is 0 */
    uint8_t has_room, room_has_rank, room_has_ahead;
    uint32_t room_code, room_members, room_rank; /* your rank in the room (room_has_rank: you have a score) */
    uint32_t room_left;                         /* seconds left */
    int32_t room_score, room_ahead;             /* your score in the room, and the score of the
                                                 * player just ahead of you */
    uint32_t room_ahead_avatar;
    char room_ahead_name[48];
} records_board;

/* The leaderboard of mode in the game at path; returns 0 when offline, not linked to an account, a development build,
 * or when there is none. May be called every frame, so it must be fast. The weak definition returns 0. */
int records_board_get(const char *path, const char *mode, uint32_t balance, records_board *out);

/* The boards for the records panel (GET /api/device/board): the top three, the player just ahead of you, and you; one
 * world board and one for today. */
#define RECORDS_ROWS 5u
typedef struct records_row {
    uint32_t rank;
    int32_t score;
    uint32_t avatar;
    uint8_t me;
    char name[48];
} records_row;

typedef struct records_detail {
    uint32_t players[2]; /* 0 world, 1 today */
    uint32_t count[2];
    records_row rows[2][RECORDS_ROWS];
    uint32_t achievers;  /* number of players of this game */
    uint32_t achieved[GWP_RECORD_ACHIEVEMENTS]; /* how many players unlocked each achievement (by declaration index) */
} records_detail;

/* Starts fetching the panel data of mode in the game at path and returns 0; returns -1 when offline or not linked to
 * an account. records_fetched gives the result: 1 done (*out is valid), 0 still fetching, -1 failed. Both are weak
 * definitions (returning -1). */
int records_fetch(const char *path, const char *mode);
int records_fetched(records_detail *out);

/* ---- Challenges (docs/device-api.md): provided by handhelds that can go online, all weak
 * definitions (offline) ---- */

typedef struct records_room {
    uint32_t code;         /* a 4-digit number */
    char mode[GWP_RECORD_ID_LEN];
    char owner[48];        /* who started it */
    uint32_t owner_avatar;
    int32_t target;        /* personal best of the player who started it */
    uint32_t line;         /* the challenge line (an index for records_phrase) */
    uint32_t members;
    uint32_t left;         /* seconds left (when it was fetched) */
    /* Only for the challenge you are in: */
    uint32_t rank;         /* your rank; 0: no score yet */
    int32_t score;
    uint32_t scored;       /* number of players with a score */
    uint8_t has_ahead;
    int32_t ahead;         /* score of the player just ahead of you */
    char ahead_name[48];
    uint32_t count;
    records_row rows[RECORDS_ROWS]; /* the room's board: the top three, the player just ahead of you, and you */
    char url[128];         /* address of the challenge page (for the QR code) */
} records_room;

#define RECORDS_OPEN_ROOMS 4u
typedef struct records_rooms {
    uint8_t has_mine;
    records_room mine;     /* the one you are in (the results of create and join are also here) */
    uint32_t count;
    records_room open[RECORDS_OPEN_ROOMS]; /* other challenges of this game in progress; one looked up
                                            * by code is in open[0] */
    uint32_t busy;         /* RECORDS_ERR_BUSY: the code of the challenge you are in */
} records_rooms;

enum { RECORDS_LIST, RECORDS_FIND, RECORDS_CREATE, RECORDS_JOIN };
enum {
    RECORDS_ERR_FAIL = -1,   /* network or service error, or offline */
    RECORDS_ERR_NONE = -2,   /* no such challenge (or it has ended) */
    RECORDS_ERR_FULL = -3,   /* full, 100 players */
    RECORDS_ERR_BUSY = -4,   /* already in another challenge of this game (busy is its code) */
    RECORDS_ERR_NOBEST = -5, /* no personal best, so you cannot start one */
    RECORDS_ERR_UNBOUND = -6, /* this handheld is not linked to an account */
};

/* Starts a challenge request on the records thread, one at a time (a new one replaces one that has not come back),
 * for the game at path (records_path()): RECORDS_LIST the challenge you are in and those in progress, RECORDS_FIND
 * the one with code, RECORDS_CREATE start one with mode and line, RECORDS_JOIN join code; when leave is true, first
 * leave the one you are in. Returns 0 when started, -1 when offline or not linked to an account. */
int records_challenge(const char *path, int what, uint32_t code, const char *mode, uint32_t line, int leave);
/* The result: 1 done (*out is valid), 0 still working, RECORDS_ERR_* failed. After a successful create or join, the
 * game's leaderboard summary switches to the new challenge. */
int records_challenged(records_rooms *out);

/* Challenge lines: the platform's 8, followed by those in the game's manifest (at most 4). */
#define RECORDS_PLATFORM_LINES 8u
uint32_t records_phrase_count(void);
void records_phrase(uint32_t i, int zh, char *out, uint32_t cap);

/* ---- For the system UI (apps/records_ui.c, the main menu) ---- */

uint32_t records_mode_count(void);
uint32_t records_achievement_count(void);
const gwp_mode *records_mode(uint32_t i);
/* Achievement i (the fixed-size part: id and flags); NULL when there is none. */
const gwp_achievement *records_achievement(uint32_t i);
/* A text in the records section (offsets for two languages, like gwp_mode.name): in the system language, or English
 * when that is missing; read from the game package. */
void records_text(const uint32_t texts[2], int zh, char *out, uint32_t cap);
/* The personal best of this mode on the card (current balance version): returns 1 when there is one. */
int records_best(uint32_t mode, int32_t *best);
/* Whether the achievement is unlocked. */
int records_is_unlocked(uint32_t achievement);
/* Writes a score as ASCII in the manifest's display format (without a unit), same as the labels from lines: 58,
 * 182,400, 1:02.33, S4 182. */
void records_format(uint32_t mode, int32_t score, char *out, uint32_t cap);
/* a is better than b. */
int records_beats(uint32_t mode, int32_t a, int32_t b);
/* The mode of the last run started (kept in slot 4, across launches); 0 (the main mode) when there is none. */
uint32_t records_last_mode(void);
/* This game's leaderboard summary (records_board_get); mode is the declaration index. */
int records_board_of(uint32_t mode, records_board *out);
/* The path of the game package (as given to records_start) and the game's frame rate. */
const char *records_path(void);
uint32_t records_fps(void);
/* For looking at a game that is not running, from the main menu: finds the records section in the package and reads
 * it; personal bests and achievements come from slot 4 of /saves/<id>/. Returns -1 when nothing is declared. */
int records_open(const char *path, const char *id);

/* The result of a run (for the results bar): decided when the run's score is submitted, ends
 * when the next run begins. */
enum { RECORDS_PLAIN, RECORDS_BEST, RECORDS_BACK, RECORDS_WORLD }; /* not improved, new personal best, taken
                                                                    * back, new world record */
typedef struct records_outcome {
    uint32_t serial;  /* how many scores were submitted during this launch; 0: none yet */
    int open;         /* showing the result: after the submit, before the next run begins */
    int online;       /* there was an online leaderboard at the submit */
    uint32_t mode;
    int32_t score;
    uint32_t kind;    /* RECORDS_* */
    int32_t gain;     /* RECORDS_BEST: how much better than the old personal best (absolute value, in the unit of the
                       * score); -1 for a first score */
    char rival[48];   /* RECORDS_BACK: the player you passed again */
    uint32_t reported; /* the board's reported at the submit: when it changes, the ranking of this run has come back */
    int room;          /* in a challenge of this mode at the submit */
    uint32_t room_rank; /* your rank in the room before the submit (0: no score yet), so that the results bar
                         * can say "up to rank N" */
} records_outcome;

const records_outcome *records_last(void);

/* Unlocked achievements wait in a queue to be shown as a badge (taken by apps/records_ui.c): returns 1 when it got
 * one; the value is the declaration index. */
int records_next_unlock(uint32_t *achievement);

#endif
