/* Reading a game package that has a digests section (GWP_SECTION_DIGESTS in gwp.h; the format is described in
 * docs/game-package.md): every read is checked against the SHA-256 of its block, and each block is checked only once.
 * Reason: a large package can then start without reading the whole file first.
 * Packages without the section are read as they are. The G&W never gets such a package and does no checking. */
#ifndef GWGO_PACK_H
#define GWGO_PACK_H

#include <stdint.h>

#include "gw/gwp.h"
#include "hal/hal.h"

#define PACK_MAX_SIZE   (1u << 30) /* the largest package with a digests section */
#define PACK_MAX_BLOCKS (PACK_MAX_SIZE / GWP_DIGEST_BLOCK)
#define PACK_SECTIONS   64u
/* The head is the header, the section directory and the digests section: the part the signature covers. */
#define PACK_HEAD_MAX \
    ((sizeof(gwp_header) + PACK_SECTIONS * sizeof(gwp_section) + GWP_SECTION_ALIGN - 1u) / GWP_SECTION_ALIGN * GWP_SECTION_ALIGN + \
     sizeof(gwp_digests) + PACK_MAX_BLOCKS * GWP_DIGEST_SIZE)
/* This many bytes from the start of the file are enough for pack_head_size. */
#define PACK_PROBE (sizeof(gwp_header) + sizeof(gwp_section))
/* The signed message, and what the content digest is computed over: this text, then the head. */
#define PACK_MESSAGE "abxys-package\n"

typedef struct pack_layout {
    uint32_t size;          /* of the file */
    uint32_t head;          /* where the head ends */
    uint32_t tail;          /* where the signature section starts */
    uint32_t blocks;
    const uint8_t *digests; /* points into the head */
} pack_layout;

/* The size of the head, from the first PACK_PROBE bytes of the file: 0 when the package has no digests section,
 * UINT32_MAX when it has one that cannot be right. */
uint32_t pack_head_size(const uint8_t *start);
/* Checks a whole head (pack_head_size bytes) of a file of size bytes. Returns NULL when it is good and fills in out,
 * otherwise the reason. Does not check the signature. */
const char *pack_check_head(const uint8_t *head, uint32_t head_size, uint32_t size, pack_layout *out);
/* Checks the signature section itself, which nothing else covers: a known algorithm and only zeros in the reserved
 * bytes. Returns NULL when it is good. Does not verify the signature. */
const char *pack_check_tail(const gwp_signature *s);
/* The bytes of the file that the digest of block k covers: [*from, *to), empty when the block is all head. */
void pack_block(const pack_layout *l, uint32_t k, uint32_t *from, uint32_t *to);

/* The package of the running game. pack_open reads the head of f; from then on pack_read checks what it reads, until
 * pack_close. Returns -1 with the reason when the package must not be used; a package without a digests section is
 * fine and is simply not checked. */
int pack_open(hal_file *f, const char **reason);
void pack_close(void);
int pack_checked(void); /* 1 when the open package has a digests section */
/* The content digest of the open package (only when pack_checked). */
void pack_content(uint8_t out[GWP_DIGEST_SIZE]);
/* Reads len bytes at off; f is any handle of the package of the running game. Returns 1, or 0 when the card cannot be
 * read or the data does not match its digest (then pack_bad is 1 too). */
int pack_read(hal_file *f, uint32_t off, void *buf, uint32_t len);
/* Checks a little (PACK_STEP bytes) of the first block from off on, or of the one after it, that has not been checked
 * yet. Called once per frame while music plays, so that no frame has to check a whole block for the music. */
#define PACK_STEP 4096u
void pack_ahead(hal_file *f, uint32_t off);
/* 1 once data did not match its digest: the game must not go on. */
int pack_bad(void);
/* Called when that happened while the game was running: tells the player and leaves the game. Provided by
 * apps/game.c; does nothing in the Host Runtime, which has no packages. */
void pack_stop(void);

/* SHA-256, provided by the store module (hardware instructions when the CPU has them). i is one of two independent
 * computations. pack_sha_start returns -1 when there is none (the default): packages with a digests section are then
 * refused. */
int pack_sha_start(int i);
void pack_sha_add(int i, const void *data, uint32_t len);
void pack_sha_end(int i, uint8_t out[GWP_DIGEST_SIZE]);

#endif
