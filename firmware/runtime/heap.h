/* The game heap: a first-fit free list, sorted by address; a freed block is merged with its free neighbors.
 * Each allocation takes an 8-byte block header plus its size rounded up to a multiple of 8, and gw->mem->heap_free
 * equals the total minus what the allocated blocks take. The Host Runtime implements these functions with the system
 * malloc (simulator/port.c) and counts by the same rule, so gw->mem->heap_free is the same on both sides
 * (fragmentation only decides whether an allocation succeeds on the device). */
#ifndef GWGO_HEAP_H
#define GWGO_HEAP_H

#include <stdint.h>

/* The heap space actually taken by an allocation of bytes bytes. */
#define HEAP_COST(bytes) (8u + (((bytes) + 7u) & ~7u))

/* Builds the heap in [start, start + size); start is aligned to 8 bytes, size is rounded down to a multiple of 8. */
void heap_init(uintptr_t start, uint32_t size);
void *heap_alloc(uint32_t bytes);
/* Frees a pointer returned by heap_alloc. NULL is ignored; for a pointer that is not from this heap, or a double
 * free, returns -1 and does nothing. */
int heap_free(void *ptr);
/* The total minus what the allocated blocks take. */
uint32_t heap_available(void);
/* The highest sum of what the allocated blocks took since heap_init. */
uint32_t heap_peak(void);
/* The address up to which the heap has ever been used: no block was ever allocated from here on (not even a block
 * header was written there). Most games ask for much more heap than they use. */
uintptr_t heap_reach(void);

/* The allocator's own state (the block headers are all in the heap). When online play rolls back and recomputes
 * frames (docs/netplay.md), it is saved and restored together with the game's memory. Only platforms that load code
 * from the game package (HAL_STATIC_GAME is 0) use heap.c, and only they roll back. */
typedef struct heap_state {
    uintptr_t origin;
    uint32_t start, end, free_head, used, reach;
} heap_state;
void heap_save(heap_state *out);
void heap_load(const heap_state *in);

#endif
