#include "services/audio.h"

#include "hal/hal.h"

#include <string.h>

#define QUEUE 64u /* a power of 2 */

typedef struct {
    uint32_t at;
    uint8_t op; /* 0 play, 1 stop, 2 master volume, 3 volume of a voice, 4 speed of a voice, 5 pause or resume a voice
                 * (loop says whether to pause), 6 gains of sound effects and music (rate, start) */
    uint8_t voice, volume, loop;
    uint32_t rate, start; /* for play and change of speed */
    gwm_sound sound;
} audio_cmd;

static gw_mixer mixer;
static audio_cmd queue[QUEUE];
static volatile uint32_t q_head, q_tail; /* the main loop writes head, the interrupt reads tail */
static volatile uint32_t position;
static int16_t *capture_buf;
static uint32_t capture_len;
static volatile uint32_t capture_done;
static int running;

static int push(const audio_cmd *c)
{
    uint32_t h = q_head;
    if (h - q_tail == QUEUE) {
        return -1;
    }
    queue[h & (QUEUE - 1u)] = *c;
    __sync_synchronize();
    q_head = h + 1u;
    return 0;
}

static void apply(const audio_cmd *c)
{
    switch (c->op) {
    case 0:
        gwm_play_at(&mixer, c->voice, &c->sound, c->volume, c->loop, c->rate, c->start);
        break;
    case 4:
        gwm_set_rate(&mixer, c->voice, c->rate);
        break;
    case 5:
        gwm_pause(&mixer, c->voice, c->loop);
        break;
    case 1:
        gwm_stop(&mixer, c->voice);
        break;
    case 3:
        gwm_set_volume(&mixer, c->voice, c->volume);
        break;
    case 6:
        gwm_set_gains(&mixer, c->rate, c->start);
        break;
    default:
        gwm_set_master(&mixer, c->volume);
        break;
    }
}

/* Called in the DMA interrupt: splits at the sample positions of the commands and mixes piece by piece. */
static void fill(int16_t *dst, uint32_t n)
{
    uint32_t pos = position;
    while (n != 0) {
        uint32_t chunk = n;
        while (q_tail != q_head) {
            const audio_cmd *c = &queue[q_tail & (QUEUE - 1u)];
            if (c->at != AUDIO_ASAP && c->at > pos) {
                if (c->at - pos < chunk) {
                    chunk = c->at - pos;
                }
                break;
            }
            apply(c);
            __sync_synchronize();
            q_tail = q_tail + 1u;
        }
        gwm_render(&mixer, dst, chunk);
        if (capture_buf != 0 && capture_done < capture_len) {
            uint32_t k = capture_len - capture_done < chunk ? capture_len - capture_done : chunk;
            memcpy(capture_buf + capture_done, dst, k * sizeof(int16_t));
            capture_done += k;
        }
        dst += chunk;
        pos += chunk;
        n -= chunk;
    }
    position = pos;
}

int audio_start(void)
{
    gwm_init(&mixer);
    position = 0;
    return audio_resume();
}

void audio_stop(void)
{
    hal_audio_stop();
    running = 0;
}

int audio_suspend(void)
{
    int was = running;
    audio_stop();
    return was;
}

int audio_resume(void)
{
    /* Mixing is fixed at AUDIO_RATE; a device with another output rate would need resampling, and there is none yet. */
    int rc = hal_device_info()->audio_rate == AUDIO_RATE ? hal_audio_start(AUDIO_RATE, fill) : -1;
    running = rc == 0;
    return rc;
}

int audio_play_at(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start)
{
    audio_cmd c = {at, 0, (uint8_t)voice, volume, (uint8_t)(loop != 0), rate, start, *sound};
    return voice < GWM_VOICES ? push(&c) : -1;
}

int audio_play(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop)
{
    return audio_play_at(at, voice, sound, volume, loop, GWM_RATE_ONE, 0);
}

int audio_voice_rate(uint32_t at, uint32_t voice, uint32_t rate)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 4;
    c.voice = (uint8_t)voice;
    c.rate = rate;
    return voice < GWM_VOICES ? push(&c) : -1;
}

int audio_voice_pause(uint32_t at, uint32_t voice, int paused)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 5;
    c.voice = (uint8_t)voice;
    c.loop = (uint8_t)(paused != 0);
    return voice < GWM_VOICES ? push(&c) : -1;
}

int audio_stop_voice(uint32_t at, uint32_t voice)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 1;
    c.voice = (uint8_t)voice;
    return push(&c);
}

int audio_master(uint32_t at, uint8_t volume)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 2;
    c.volume = volume;
    return push(&c);
}

int audio_gains(uint32_t at, uint32_t sfx, uint32_t music)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 6;
    c.rate = sfx;
    c.start = music;
    return push(&c);
}

int audio_voice_volume(uint32_t at, uint32_t voice, uint8_t volume)
{
    audio_cmd c;
    memset(&c, 0, sizeof(c));
    c.at = at;
    c.op = 3;
    c.voice = (uint8_t)voice;
    c.volume = volume;
    return voice < GWM_VOICES ? push(&c) : -1;
}

uint8_t audio_master_now(void)
{
    return mixer.master;
}

uint32_t audio_position(void)
{
    return position;
}

void audio_capture(int16_t *buf, uint32_t n)
{
    capture_done = 0;
    capture_len = n;
    capture_buf = buf;
}

uint32_t audio_captured(void)
{
    return capture_done;
}
