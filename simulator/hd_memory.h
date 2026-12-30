/* HD memory for the ports that run on an operating system (hal_device in hal/hal.h). */
#ifndef GWGO_HD_MEMORY_H
#define GWGO_HD_MEMORY_H

#include <stdint.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

#include "hal/hal.h"

/* Sets aside the addresses; memory is only taken by the pages that are written. Asks for less when the system refuses. */
static inline void hd_memory_reserve(hal_device *device)
{
#ifdef MAP_NORESERVE
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
#else
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#endif
    for (uint32_t size = HAL_HD_MEMORY_MAX; size >= 64u * 1024u * 1024u; size /= 2u) {
        void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, flags, -1, 0);
        if (mem != MAP_FAILED) {
            device->hd_memory = mem;
            device->hd_memory_max = size;
            return;
        }
    }
}

/* What a game may fill, in bytes: a quarter of the machine's memory, but never more than half of what is free now (0 when
 * the system does not say). Android keeps much of the memory for itself and ends programs when it runs short; on other
 * systems there is no swap to fall back on. */
static inline uint32_t hd_memory_limit(uint64_t total, uint64_t available)
{
    uint64_t share = total / 4u;
    if (available != 0u && available / 2u < share) {
        share = available / 2u;
    }
    return share < HAL_HD_MEMORY_MAX ? (uint32_t)share : HAL_HD_MEMORY_MAX;
}

static inline uint32_t hd_memory_share(void)
{
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || page <= 0) {
        return 0;
    }
    unsigned long long available = 0;
    char line[128];
    FILE *f = fopen("/proc/meminfo", "r");
    while (f != NULL && fgets(line, sizeof(line), f) != NULL && sscanf(line, "MemAvailable: %llu kB", &available) != 1) {
    }
    if (f != NULL) {
        fclose(f);
    }
    return hd_memory_limit((uint64_t)pages * (uint64_t)page, (uint64_t)available * 1024u);
}

#endif
