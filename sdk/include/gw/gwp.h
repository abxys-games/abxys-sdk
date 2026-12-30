/* Binary format of .gwp game packages (format version 1): the file header and the section directory. Incompatible
 * changes must raise GWP_FORMAT.
 * Written by gw pack; devices and tools share these definitions. All integers are little-endian and structs are aligned
 * to 4 bytes, so the layout is exactly the same on the desktop and on devices. The format is described in
 * docs/game-package.md. */
#ifndef GW_GWP_H
#define GW_GWP_H

#include "gw_common.h"

GW_EXTERN_C_BEGIN

#define GWP_MAGIC          0x4B505747u  /* The first 4 bytes of the file are "GWPK"; this is their value when read as
                                         * little-endian */
#define GWP_FORMAT         1u
#define GWP_ID_LEN         64u          /* Reverse domain name, e.g. org.example.snake, padded with NUL */
#define GWP_NAME_LEN       32u          /* Display name, UTF-8, padded with NUL */
#define GWP_SECTION_ALIGN  32u          /* Sections are aligned to cache lines */
#define GWP_COVER_WIDTH    128u
#define GWP_COVER_HEIGHT   128u         /* The cover is 128x128 raw RGB565 pixels */
#define GWP_COVER_2X_WIDTH  256u
#define GWP_COVER_2X_HEIGHT 256u        /* The large cover is 256x256 raw RGB565 pixels */

/* Section types */
#define GWP_SECTION_CODE   1u  /* Code and data, linked at address 0 */
#define GWP_SECTION_RELOC  2u  /* Relocation table: offsets of values that need the load address added (array of
                                * uint32) */
#define GWP_SECTION_COVER  3u  /* Cover */
#define GWP_SECTION_ASSETS 4u  /* Asset directory and asset data, shared by all architectures */
#define GWP_SECTION_COVER_2X 5u /* Optional large cover for launchers on high-resolution screens; systems that do not
                                 * know it ignore this section */
#define GWP_SECTION_SIGNATURE 6u /* Platform signature, always the last section, contains gwp_signature; systems that do
                                  * not know it ignore this section */
#define GWP_SECTION_ASSETS_CLASSIC 7u /* Assets in the format of the classic profile: only in modern profile games that
                                       * are compatible with G&W; used when a device without the modern profile runs the
                                       * game on the classic profile */
#define GWP_SECTION_SCREENS 8u /* Which screen layers the game provides (gwp_screens): a game with only the pixel layer
                                * does not have this section; systems that do not know it ignore this section */
/* 9 is a file in a system package (GWP_SECTION_FILE in modules/store/system.h) */
#define GWP_SECTION_RECORDS 10u /* Ranked modes and achievements (gwp_records): a game that declares none does not have
                                 * this section; systems that do not know it ignore this section */
#define GWP_SECTION_NETPLAY 11u /* Online modes (gwp_netplay): a game that declares none does not have this section and
                                 * does not appear in the online entry; G&W ignores this section */
/* 12 is the name in Simplified Chinese (GWP_SECTION_NAME_ZH in firmware/apps/library.h): used only by the main menu,
 * not part of the interface for games */
#define GWP_SECTION_DIGESTS 13u /* SHA-256 of every block of the file (gwp_digests, ABI 2.18), always the first section:
                                 * the package can start without being read as a whole. Such a package is signed in
                                 * another way, see gwp_digests */

/* Signature algorithms */
#define GWP_SIG_NONE        0u  /* Not signed: the placeholder written by gw pack */
#define GWP_SIG_ECDSA_P256  1u  /* ECDSA P-256 with SHA-256 as the digest */

/* The code section starts with this struct, followed directly by image_size bytes of code and data. All offsets are
 * relative to the load address (the first byte of the code and data).
 * The loader reads the code and data, adds the load address to the 32-bit value at each offset in the relocation table,
 * clears the bss_size bytes after it to zero, calls the functions in .init_array in order, and then calls gw_main
 * through entry. */
typedef struct gwp_code {
    uint32_t entry;        /* Offset of gw_main; the lowest bit is 1 for Thumb code */
    uint32_t image_size;   /* Number of bytes of code and data */
    uint32_t bss_size;     /* Number of bytes to clear to zero after the code and data */
    uint32_t init_array;   /* Offset of .init_array */
    uint32_t init_count;   /* Number of entries in .init_array */
    uint32_t reserved[3];  /* gw writes the number of bytes of instructions into entry 0 (the rest is data), used by
                            * the platform checks and the sandbox on handhelds. 0 in packages built by gw 0.2.29 or
                            * earlier. Entry 1 holds flags for the system, not part of the interface for games
                            * (LOADER_CODE_* in firmware/runtime/loader.h) */
} gwp_code;

/* Content of the signature section. gw pack writes a placeholder section whose algorithm is GWP_SIG_NONE; when the
 * platform publishes the package, it fills in this section and its crc32 in the section directory in place, and all
 * other bytes of the package stay the same. The signed message is every byte from the start of the file up to the data
 * of the signature section, with the crc32 in the directory entry of the signature section taken as 0.
 * The signature section must be the last entry of the section directory and its data must be exactly the last 128 bytes
 * of the file, otherwise the signature is invalid. */
typedef struct gwp_signature {
    uint32_t algorithm;           /* GWP_SIG_* */
    uint32_t key_id;              /* Number of the platform key, increased by 1 when the key is replaced */
    uint8_t  signature[64];       /* r and s, 32 bytes each, big-endian */
    uint8_t  reserved[56];        /* Set to 0, not covered by the signature */
} gwp_signature;

/* Content of the digests section: this struct, followed by block_count SHA-256 digests. Its data comes right after the
 * section directory; the header, the directory and this section together are the head of the package.
 * Block k is bytes k * block_size to (k + 1) * block_size of the file, and block_count blocks reach up to the signature
 * section. A digest covers the bytes of its block that are not in the head; it is all zero when the whole block is in
 * the head.
 * The signed message of such a package is the text "abxys-package" and a newline, followed by the head. The crc32 of
 * the signature section in the directory is always 0 and its data starts at a multiple of GWP_DIGESTS_TAIL_ALIGN, so
 * signing changes only the last 128 bytes of the file. The full rules are in docs/game-package.md. */
#define GWP_DIGEST_BLOCK       65536u /* the only block_size there is now */
#define GWP_DIGEST_SIZE        32u
#define GWP_DIGESTS_TAIL_ALIGN 512u
#define GWP_DIGESTS_ABI_MINOR  18u    /* the package asks for at least ABI 2.18, so that older systems refuse it */
typedef struct gwp_digests {
    uint32_t block_size;
    uint32_t block_count;
    uint32_t reserved[6]; /* 0 */
} gwp_digests;

/* Content of the screens section ("screens" in game.json; for the rules see "Screen modes" in gw_api.h): the pixel
 * layer always exists, unless the game declares GWP_SCREENS_HD_ONLY. */
#define GWP_SCREENS_HD    (1u << 0) /* Provides hd */
#define GWP_SCREENS_4_3   (1u << 1) /* Provides a 4:3 native version (canvas 640x480) */
#define GWP_SCREENS_3_2   (1u << 2) /* Provides a 3:2 native version (canvas 720x480) */
#define GWP_SCREENS_16_9  (1u << 3) /* Provides a 16:9 native version (canvas 853x480) */
#define GWP_SCREENS_HD_ONLY (1u << 4) /* No pixel layer: only runs where hd or a native version fits ("hd_only" in
                                       * game.json, ABI 2.17) */
#define GWP_SCREENS_RATIOS (GWP_SCREENS_4_3 | GWP_SCREENS_3_2 | GWP_SCREENS_16_9)
typedef struct gwp_screens {
    uint32_t flags; /* GWP_SCREENS_* */
} gwp_screens;

/* Content of the records section ("records" in game.json; the rules are in docs/records.md): gwp_records, then
 * mode_count gwp_mode, achievement_count gwp_achievement, one gwp_lines (challenge lines added by the game), and
 * finally the string area. Strings are NUL-terminated UTF-8, given as offsets from the start of this section, 0 if
 * there is none; each text has two entries, indexed by GW_LANG_* (0 English, 1 Simplified Chinese). The game runtime
 * uses only the fixed-size part; names and descriptions are for the launcher and the website. */
#define GWP_RECORD_MODES        8u  /* Maximum number of ranked modes */
#define GWP_RECORD_ACHIEVEMENTS 64u /* Maximum number of achievements */
#define GWP_RECORD_ID_LEN       16u /* id of a mode or achievement: lowercase letters, digits and hyphens, at most 15
                                     * characters, padded with NUL */
#define GWP_RECORD_GRADES       24u /* Maximum number of grades */
#define GWP_GRADE_LEN           8u  /* Name of a grade: ASCII, at most 7 characters, padded with NUL */

#define GWP_BETTER_HIGHER 0u /* A larger score is better */
#define GWP_BETTER_LOWER  1u /* A smaller score is better (time) */

#define GWP_DISPLAY_NUMBER 0u /* A number and a unit: 58 jumps */
#define GWP_DISPLAY_TIME   1u /* The score is a number of frames, shown as 1:02.33 using the frame rate of the game */
#define GWP_DISPLAY_GRADE  2u /* The score is grade index * 65536 + number; grades are compared first, then numbers: S4
                               * 182 lines */

#define GWP_MODE_DAILY 1u /* gwp_mode.flags: daily run, has only a ranking for today; the personal best counts only for
                           * today (UTC), and the seed is gw_record_today() */

#define GWP_ACHIEVEMENT_HIDDEN 1u /* Do not show the name and description before it is unlocked */

/* Content of the online section ("netplay" in game.json; the rules are in docs/netplay.md): gwp_netplay, then
 * mode_count gwp_net_mode.
 * Number of seats = teams * players per team (team_min to team_max), at most GW_MAX_SEATS; teams are assigned in
 * consecutive seat order: with k players per team, the first k seats are team 0. */
#define GWP_NETPLAY_MODES 4u

typedef struct gwp_netplay {
    uint32_t mode_count; /* 1-4 */
} gwp_netplay;

typedef struct gwp_net_mode {
    char    id[GWP_RECORD_ID_LEN]; /* Same as the id of a records mode */
    uint8_t teams;                 /* Number of teams, 1-4 (co-op is 1 team) */
    uint8_t team_min, team_max;    /* Minimum and maximum number of seats per team */
    uint8_t min_humans;            /* Minimum number of humans; the other seats are filled by the CPU of the game */
    char    name[2][32];           /* Name of the mode, UTF-8, padded with NUL; indexed by GW_LANG_* */
} gwp_net_mode;

typedef struct gwp_records {
    uint32_t mode_count;        /* 0-8, the first one is the main mode */
    uint32_t achievement_count; /* 0-64 */
} gwp_records;

typedef struct gwp_mode {
    char     id[GWP_RECORD_ID_LEN];
    uint8_t  better;        /* GWP_BETTER_* */
    uint8_t  display;       /* GWP_DISPLAY_* */
    uint16_t balance;       /* Balance version, from 1: increased by 1 when the rules change so much that old and new
                             * scores cannot be compared; personal bests and rankings then start over separately */
    int32_t  max;           /* Upper limit of the score; scores above it are not accepted */
    uint16_t grade_count;   /* GWP_DISPLAY_GRADE: number of grades; grades lists them from lowest to highest */
    uint16_t flags;         /* GWP_MODE_* (ABI 2.11; 0 in earlier packages) */
    char     grades[GWP_RECORD_GRADES][GWP_GRADE_LEN];
    uint32_t name[2];       /* Name */
    uint32_t measure[2];    /* One sentence on what is compared: time to clear 40 lines, shorter is better */
    uint32_t unit[2];       /* Unit of the number (jumps, lines), optional */
} gwp_mode;

typedef struct gwp_achievement {
    char     id[GWP_RECORD_ID_LEN];
    uint32_t flags;          /* GWP_ACHIEVEMENT_* */
    uint32_t name[2];
    uint32_t description[2]; /* How to unlock it */
} gwp_achievement;

/* Challenge lines (docs/records.md): when starting a challenge, the player picks one line from the 8 of the platform
 * and these. Packages built by early versions of gw do not have this block (the string area follows directly after the
 * achievements), so check the magic number when reading. */
#define GWP_CHALLENGE_LINES 4u
#define GWP_LINES_MAGIC     0x4C435747u /* "GWCL" */
typedef struct gwp_lines {
    uint32_t magic;                        /* GWP_LINES_MAGIC */
    uint32_t count;                        /* 0-4 */
    uint32_t text[GWP_CHALLENGE_LINES][2]; /* Each line in two languages */
} gwp_lines;

/* File header, at the start of the file. */
typedef struct gwp_header {
    uint32_t magic;               /* GWP_MAGIC */
    uint16_t format;              /* GWP_FORMAT */
    uint16_t header_size;         /* sizeof(gwp_header); gets larger when fields are added later */
    uint16_t abi_major;           /* The ABI version the game was compiled with */
    uint16_t abi_minor;
    char     id[GWP_ID_LEN];
    char     name[GWP_NAME_LEN];
    uint16_t version[3];          /* Game version: major, minor, patch */
    uint8_t  fps;                 /* 60 or 30 */
    uint8_t  tier;                /* GW_TIER_* (gw_common.h) */
    uint16_t width;               /* Logical resolution: 320x240 on the classic profile; on the modern profile the
                                   * device gives the width, so this is 0x240 */
    uint16_t height;
    uint32_t buttons;             /* Required logical buttons, GW_BUTTON_* bit mask */
    uint32_t heap_size;           /* Memory requirements (bytes) */
    uint32_t stack_size;
    uint32_t section_count;       /* Number of entries in the section directory */
    uint32_t section_offset;      /* Offset of the section directory in the file */
    uint32_t header_crc32;        /* CRC32 of this struct, computed with this field taken as 0 */
} gwp_header;

/* One entry of the section directory. */
typedef struct gwp_section {
    uint32_t type;                /* GWP_SECTION_* */
    uint32_t profile;             /* GW_PROFILE_*; GW_PROFILE_ANY for assets and covers */
    uint32_t offset;              /* Offset in the file, aligned to GWP_SECTION_ALIGN */
    uint32_t size;                /* Number of bytes */
    uint32_t crc32;
    uint32_t mem_size;            /* Memory taken by the code section after loading (including BSS); 0 for other
                                   * sections */
} gwp_section;

GW_STATIC_ASSERT(sizeof(gwp_header) == 144, "gwp_header layout");
GW_STATIC_ASSERT(sizeof(gwp_net_mode) == 84, "gwp_net_mode layout");
GW_STATIC_ASSERT(offsetof(gwp_header, id) == 12, "gwp_header.id offset");
GW_STATIC_ASSERT(offsetof(gwp_header, name) == 76, "gwp_header.name offset");
GW_STATIC_ASSERT(offsetof(gwp_header, version) == 108, "gwp_header.version offset");
GW_STATIC_ASSERT(offsetof(gwp_header, fps) == 114, "gwp_header.fps offset");
GW_STATIC_ASSERT(offsetof(gwp_header, buttons) == 120, "gwp_header.buttons offset");
GW_STATIC_ASSERT(offsetof(gwp_header, header_crc32) == 140, "gwp_header.header_crc32 offset");
GW_STATIC_ASSERT(sizeof(gwp_section) == 24, "gwp_section layout");
GW_STATIC_ASSERT(sizeof(gwp_code) == 32, "gwp_code layout");
GW_STATIC_ASSERT(sizeof(gwp_signature) == 128, "gwp_signature layout");
GW_STATIC_ASSERT(sizeof(gwp_digests) == 32, "gwp_digests layout");
GW_STATIC_ASSERT(sizeof(gwp_screens) == 4, "gwp_screens layout");
GW_STATIC_ASSERT(sizeof(gwp_records) == 8, "gwp_records layout");
GW_STATIC_ASSERT(sizeof(gwp_mode) == 244, "gwp_mode layout");
GW_STATIC_ASSERT(sizeof(gwp_achievement) == 36, "gwp_achievement layout");
GW_STATIC_ASSERT(sizeof(gwp_lines) == 40, "gwp_lines layout");
GW_STATIC_ASSERT(offsetof(gwp_section, crc32) == 16, "gwp_section.crc32 offset");

GW_EXTERN_C_END

#endif
