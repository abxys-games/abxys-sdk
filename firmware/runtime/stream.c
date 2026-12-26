#include "runtime/stream.h"

#include "hal/hal.h"


#include <string.h>

#define SLOTS 16u /* 2 的幂 */

typedef struct {
    uint32_t block;
    uint32_t len;
    uint8_t data[GWA_SOUND_BLOCK];
} slot;

/* 队列是大块数据，位置由平台决定（G&W 上在 AHB SRAM，不缓存）；主循环写、音频回调读。 */
HAL_BULK_BSS static slot slots[SLOTS];

static hal_file *file;
static uint32_t data_offset; /* 第 0 块在文件中的位置 */
static uint32_t block_size, blocks, samples;
static int looping;
static uint32_t loop_block;          /* 循环时播完后回到的块 */
static volatile uint32_t current_id; /* 当前流的编号，作为 sound.ctx 交给混音器 */
static volatile uint32_t head, tail;  /* 主循环写 head，中断读 tail */
static uint32_t next_block;          /* 下一个要预读的块 */
static volatile uint32_t wanted;     /* 中断最近一次要的块，队列空时主循环据此跳过去 */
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

/* 混音器的读回调（在音频中断里运行）。 */
static int32_t stream_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    if ((uint32_t)(uintptr_t)ctx != current_id || offset < data_offset || len > GWA_SOUND_BLOCK) {
        memset(buf, 0, len); /* 旧音乐的最后几块：静音 */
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
        tail = tail + 1u; /* 跳过已经过时的块 */
    }
    wanted = b;
    starved = 1;
    underruns++;
    memset(buf, 0, len);
    return (int32_t)len;
}

static int read_at(uint32_t off, void *buf, uint32_t len)
{
    uint32_t n;
    return hal_file_seek(file, off) == 0 && hal_file_read(file, buf, len, &n) == 0 && n == len;
}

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
    stream_fill(2); /* 先够播 40 多毫秒，其余在等屏幕刷新的空档里补（stream_idle） */
    s.read = stream_read;
    s.ctx = (void *)(uintptr_t)current_id;
    *sound = s;
    return 0;
}

static int32_t probe_read(void *ctx, uint32_t offset, void *buf, uint32_t len)
{
    uint32_t n;
    hal_file *f = ctx;
    return hal_file_seek(f, offset) == 0 && hal_file_read(f, buf, len, &n) == 0 && n == len ? (int32_t)len : -1;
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
        stream_fill(4); /* 快播空了 */
    } else if (queued <= SLOTS / 2u) {
        stream_fill(1); /* 一帧只消耗不到 1 块：每帧补 1 块就跟得上 */
    }
}

int stream_idle(void)
{
    return stream_fill(1) == 1u && head - tail < SLOTS;
}

/* 往队列里补读，最多 limit 块，返回读了几块。 */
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
