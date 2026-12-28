#include "runtime/stream.h"

#include "hal/hal.h"
#include "runtime/pack.h"

#include <string.h>

#define SLOTS 16u /* a power of 2 */

typedef struct {
    uint32_t block;
    uint32_t len;
    uint8_t data[GWA_SOUND_BLOCK];
} slot;

/* The queue is bulk data and the platform decides where it goes (AHB SRAM on the G&W, uncached). The main loop writes
 * it, the audio callback reads it. */
HAL_BULK_BSS static slot slots[SLOTS];

static hal_file *file;
static uint32_t data_offset; /* where block 0 is in the file */
static uint32_t block_size, blocks, samples;
static int looping;
static uint32_t loop_block;          /* the block to return to at the end when looping */
static volatile uint32_t current_id; /* number of the current stream, passed to the mixer as sound.ctx */
static volatile uint32_t head, tail;  /* the main loop writes head, the interrupt reads tail */
static uint32_t next_block;          /* the next block to read ahead */
static volatile uint32_t wanted;     /* the block the interrupt last asked for; when the queue is empty the
                                      * main loop jumps to it */
static volatile uint32_t starved;
static uint32_t underruns;
static int open;

static uint32_t block_len(uint32_t b)
{
    uint32_t per = GWA_SOUND_BLOCK_SAMPLES(block_size);
    uint32_t left = samples - b * per;
    uint32_t len = (left + 1u) / 2u + (uint32_t)sizeof(gwa_sound_block);
    return len < block_size ? len : block_size;
}

/* The mixer's read callback (runs in the audio interrupt). */
static int32_t stream_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    if ((uint32_t)(uintptr_t)ctx != current_id || offset < data_offset || len > GWA_SOUND_BLOCK) {
        memset(buf, 0, len); /* the last few blocks of the old music: silence */
        return (int32_t)len;
    }
    uint32_t b = (offset - data_offset) / block_size;
    while (tail != head) {
        slot *s = &slots[tail % SLOTS];
        if (s->block == b) {
            memcpy(buf, s->data, len);
            __sync_synchronize();
            tail = tail + 1u;
            return (int32_t)len;
        }
        tail = tail + 1u; /* skip blocks that are out of date */
    }
    wanted = b;
    starved = 1;
    underruns++;
    memset(buf, 0, len);
    return (int32_t)len;
}

static int read_at(uint32_t off, void *buf, uint32_t len) { return pack_read(file, off, buf, len); }

static int32_t file_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    (void)ctx;
    return read_at(offset, buf, len) ? (int32_t)len : -1;
}

static uint32_t stream_fill(uint32_t limit);

int stream_open(hal_file *f, uint32_t offset, int loop, uint32_t *start, gwm_sound *sound)
{
    file = f;
    gwm_sound s;
    if (gwm_sound_open(&s, file_read, 0, offset) != 0) {
        return -1;
    }
    uint32_t per = GWA_SOUND_BLOCK_SAMPLES(s.block_size);
    hal_audio_lock();
    current_id = current_id + 1u;
    head = tail = 0;
    starved = 0;
    hal_audio_unlock();
    data_offset = offset + (uint32_t)sizeof(gwa_sound);
    block_size = s.block_size;
    samples = s.sample_count;
    blocks = (samples + per - 1u) / per;
    looping = loop != 0;
    loop_block = s.loop_start / per;
    if (*start >= samples) {
        *start = 0;
    }
    next_block = *start / per;
    *start = next_block * per;
    open = 1;
    stream_fill(2); /* enough for a little over 40 ms; the rest is filled while waiting for the screen
                     * refresh (stream_idle) */
    s.read = stream_read;
    s.ctx = (void *)(uintptr_t)current_id;
    *sound = s;
    return 0;
}

static int32_t probe_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    return pack_read(ctx, offset, buf, len) ? (int32_t)len : -1;
}

int stream_probe(hal_file *f, uint32_t offset, uint32_t *start, gwm_sound *sound)
{
    gwm_sound s;
    if (gwm_sound_open(&s, probe_read, f, offset) != 0) {
        return -1;
    }
    uint32_t per = GWA_SOUND_BLOCK_SAMPLES(s.block_size);
    *start = *start >= s.sample_count ? 0u : *start / per * per;
    *sound = s;
    return 0;
}

void stream_service(void)
{
    uint32_t queued = head - tail;
    if (queued < 3u) {
        stream_fill(4); /* nearly empty */
    } else if (queued <= SLOTS / 2u) {
        stream_fill(1); /* a frame uses less than 1 block, so 1 block per frame keeps up */
    }
    if (open && next_block < blocks) { /* check the package ahead of the music, a little per frame */
        pack_ahead(file, data_offset + next_block * block_size);
    }
}

int stream_idle(void)
{
    return stream_fill(1) == 1u && head - tail < SLOTS;
}

/* Reads ahead into the queue, at most limit blocks; returns how many were read. */
static uint32_t stream_fill(uint32_t limit)
{
    uint32_t done = 0;
    if (!open || blocks == 0) {
        return 0;
    }
    if (starved && tail == head) {
        starved = 0;
        next_block = wanted + 1u;
        if (next_block >= blocks) {
            next_block = looping ? loop_block : blocks;
        }
    }
    while (limit-- != 0 && head - tail < SLOTS && next_block < blocks) {
        slot *s = &slots[head % SLOTS];
        uint32_t len = block_len(next_block);
        if (!read_at(data_offset + next_block * block_size, s->data, len)) {
            break;
        }
        s->block = next_block;
        s->len = len;
        __sync_synchronize();
        head = head + 1u;
        done++;
        next_block++;
        if (next_block == blocks && looping) {
            next_block = loop_block;
        }
    }
    return done;
}

void stream_close(void)
{
    hal_audio_lock();
    current_id = current_id + 1u;
    head = tail = 0;
    hal_audio_unlock();
    open = 0;
}

uint32_t stream_underruns(void)
{
    return underruns;
}
