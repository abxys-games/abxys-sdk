/* The game loader. (On platforms where the game is statically linked with the system, that is, when HAL_STATIC_GAME
 * in hal_port.h is 1, it only checks the header and finds the asset section.)
 * Reads a .gwp from the TF card. It first checks the header, the ABI version, the architecture profile, the screen
 * parameters and the memory needs. Only when all of them pass does it read the code section for this device's
 * architecture profile (HAL_PROFILE in hal_port.h) into the game area, check the CRC, add the load base to every
 * address word in the relocation table (32-bit on armv7em-dp, 64-bit on aarch64), zero the BSS and call .init_array.
 * The format is in sdk/include/gw/gwp.h, the steps in docs/architecture.md. */
#ifndef GWGO_LOADER_H
#define GWGO_LOADER_H

#include <stdint.h>

#include "gw/gw_api.h"
#include "gw/gwp.h"

enum {
    LOAD_OK = 0,
    LOAD_ERR_OPEN,    /* cannot open the file */
    LOAD_ERR_HEADER,  /* not a game package, or the header is damaged */
    LOAD_ERR_ABI,     /* the package format or ABI version is newer than the system */
    LOAD_ERR_PROFILE, /* no code for this device's architecture profile */
    LOAD_ERR_SCREEN,  /* profile, resolution or frame rate not supported (the G&W cannot run the modern profile) */
    LOAD_ERR_MEMORY,  /* code, data, BSS and heap do not fit in the game area, or the stack is over the limit */
    LOAD_ERR_DAMAGED, /* section out of bounds, wrong CRC, or relocation out of bounds */
    LOAD_ERR_READ,    /* error reading the card */
    LOAD_ERR_POLICY,  /* refused by an optional module, e.g. no platform signature while developer mode is off */
    LOAD_ERR_OLD,     /* the package format or the major ABI version is older than the system */
};

/* The check before loading, provided by an optional module; the store module, for example, only runs packages with a
 * platform signature while developer mode is off. Called after the header passes and before the code is read. Returns
 * 0 to allow the game, or LOADER_SANDBOX if it may only run in the sandbox. LOADER_SANDBOX_OWN is an unsigned package
 * the player copied to the card: also in the sandbox, with its own separate save data and settings (save_own_copy in
 * services/save.h). LOADER_SANDBOX_TRIAL plus a number of seconds is the trial of a paid game: also in the sandbox,
 * and it exits after that many seconds (docs/paid-games.md). A negative value refuses the game, with the reason
 * written to reason.
 * The default allows everything (the weak definition in loader.c); the G&W firmware works that way. */
#define LOADER_SANDBOX 1
#define LOADER_SANDBOX_OWN 2
#define LOADER_SANDBOX_TRIAL 1000
int loader_policy(const char *path, char *reason, uint32_t cap);
/* Why the last loader_policy call refused the game, in the UI language, for the player to read; "" when there is
 * nothing to say (the default). The reason above is English and only goes to the log. */
const char *loader_policy_text(void);

/* Flags in reserved[1] of gwp_code, written by gw pack; systems that do not know them ignore them. */
#define LOADER_CODE_PAUSES_ON_WAKE (1u << 0) /* the game handles GW_EVENT_RESUME: it shows its own pause, so the system
                                              * menu need not stop it (HAL_KEY_AWAY) */

typedef struct loaded_game {
    gwp_header header;
    uintptr_t base;         /* the load base */
    uintptr_t data_start;   /* the first page after the instructions, which are read-only in the sandbox: everything the
                             * game can change is from here on. The load base when the package does not say where the
                             * instructions end */
    uint32_t image_size;    /* code and data */
    uint32_t bss_size;
    uint32_t relocs;
    uintptr_t heap_start;   /* after the BSS, 8-byte aligned */
    uintptr_t heap_end;
    uint32_t tier;          /* the profile it runs in (GW_TIER_*): a modern-profile game that is G&W compatible runs
                             * in the classic profile on devices without the modern one */
    uint32_t assets_offset; /* where this profile's asset section is in the file; both fields
                             * are 0 when there is none */
    uint32_t assets_size;
    gw_main_fn entry;
    gwp_screens screens;    /* which screen layers the game has (all 0 when there is no screens section:
                             * only the pixel layer) */
    uint32_t records_offset; /* where the records section is in the file (read by runtime/records.c); both fields
                              * are 0 when there is none */
    uint32_t records_size;
    uint32_t code_flags;    /* LOADER_CODE_* */
    char reason[80];        /* on failure, the reason for the log: one line of English */
} loaded_game;

/* Loads path into the game area [base, limit); the stack limit is game_stack_max of the device parameters. Returns
 * LOAD_OK or LOAD_ERR_*; on failure out->reason says why. LOAD_ERR_MEMORY and the checks before it only read the
 * header and the section directory and leave the game area unchanged. */
int loader_load(const char *path, uintptr_t base, uintptr_t limit, loaded_game *out);
/* The first step of starting a game, called before audio and other threads are started. Asks loader_policy; for a
 * game that may only run in the sandbox it splits off the sandbox process (hal_sandbox_start), and all later steps
 * happen inside it. A game that must not run is not handled here: loader_load refuses it and gives the reason. */
void loader_enter_sandbox(const char *path);
/* In the process outside the sandbox: may this game play online (docs/sandbox.md)? A package with a signature may; one
 * that the player copied to the card may not, nor may a trial: it would end in the middle of a match. */
int loader_may_play_online(void);
/* After loader_load: how many seconds of the trial are left this time; 0 when it is not a trial. */
uint32_t loader_trial_left(void);
/* Trial time is counted by the process outside the sandbox with its own clock (seconds counts from this launch); gw
 * launcher on a computer has no sandbox, so there the game process counts it itself.
 * Time is recorded before it is played: at launch the next LOADER_TRIAL_AHEAD_S seconds are recorded on the card, and
 * more are recorded ahead when they are nearly used up. Reason: when the power is cut or the program is killed from
 * outside there is no time to record, so the count may only be too high, never too low. loader_trial_tick is called
 * about once a second. It returns 1 when the game should be ended: the time is up and it has not exited, or the card
 * cannot be written and the recorded time has run out. loader_trial_end is called at the end and corrects the record
 * to the time really used.
 * loader_trial_played writes the record to the card (provided by the store module; does nothing by default); it
 * returns -1 when the record was not written. */
#define LOADER_TRIAL_AHEAD_S 30u
#define LOADER_TRIAL_RETRY_S 5u  /* record ahead this long before running out: if one write fails there
                                  * are a few more chances */
#define LOADER_TRIAL_GRACE_S 30u /* time left for the game to save and exit after the trial time is up */
int loader_trial_tick(uint32_t seconds);
void loader_trial_end(uint32_t seconds);
int loader_trial_played(const char *id, uint32_t seconds);
/* A short name for the error code. */
const char *loader_error(int err);

#endif
