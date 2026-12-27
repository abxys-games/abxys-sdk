#include "gw_mixer.h"

#include "gw_adpcm.h"

#include <string.h>

int gwm_sound_open(gwm_sound *sound, gwm_read_fn read, void *ctx, uint32_t offset)
{
    gwa_sound h;
    if (read == NULL || read(ctx, offset, &h, sizeof(h)) != (int32_t)sizeof(h)) {
        return -1;
    }
    if (h.magic != GWA_SOUND_MAGIC || h.sample_rate != GWA_SOUND_RATE || h.block_size < 8 ||
        h.block_size > GWA_SOUND_BLOCK || (h.block_size & 1u) != 0) {
        return -1;
    }
    sound->read = read;
    sound->ctx = ctx;
    sound->offset = offset;
    sound->sample_count = h.sample_count;
    /* Loop points are stored in blocks (see gwa.h); a loop point past the end of the sound means
     * looping from the start. */
    sound->loop_start = (uint32_t)h.loop_block * GWA_SOUND_BLOCK_SAMPLES(h.block_size);
    if (sound->loop_start >= h.sample_count) {
        sound->loop_start = 0;
    }
    sound->block_size = h.block_size;
    sound->kind = h.kind;
    return 0;
}

void gwm_init(gw_mixer *m)
{
    memset(m, 0, sizeof(*m));
    m->master = 255;
    m->sfx_gain = 256;
    m->music_gain = 256;
}

static uint32_t clamp_rate(uint32_t rate)
{
    return rate < GWM_RATE_MIN ? GWM_RATE_MIN : rate > GWM_RATE_MAX ? GWM_RATE_MAX : rate;
}

void gwm_play_at(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start)
{
    if (voice >= GWM_VOICES || sound == NULL) {
        return;
    }
    gwm_voice *v = &m->voice[voice];
    uint32_t per_block = GWA_SOUND_BLOCK_SAMPLES(sound->block_size);
    v->sound = *sound;
    v->pos = start < sound->sample_count ? start - start % per_block : 0;
    v->volume = volume;
    v->loop = loop ? 1 : 0;
    v->rate = clamp_rate(rate);
    v->phase = 0;
    v->primed = 0;
    v->paused = 0;
    v->active = sound->sample_count > 0;
}

void gwm_play(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop)
{
    gwm_play_at(m, voice, sound, volume, loop, GWM_RATE_ONE, 0);
}

void gwm_set_rate(gw_mixer *m, uint32_t voice, uint32_t rate)
{
    if (voice < GWM_VOICES) {
        gwm_voice *v = &m->voice[voice];
        rate = clamp_rate(rate);
        if (v->rate == GWM_RATE_ONE && rate != GWM_RATE_ONE) {
            v->primed = 0; /* from original speed to a changed speed: fetch the two samples for interpolation again */
            v->phase = 0;
        }
        v->rate = rate;
    }
}

void gwm_pause(gw_mixer *m, uint32_t voice, int paused)
{
    if (voice < GWM_VOICES) {
        m->voice[voice].paused = paused ? 1 : 0;
    }
}

void gwm_stop(gw_mixer *m, uint32_t voice)
{
    if (voice < GWM_VOICES) {
        m->voice[voice].active = 0;
    }
}

void gwm_set_master(gw_mixer *m, uint8_t volume)
{
    m->master = volume;
}

void gwm_set_gains(gw_mixer *m, uint32_t sfx, uint32_t music)
{
    m->sfx_gain = (uint16_t)(sfx > 256u ? 256u : sfx);
    m->music_gain = (uint16_t)(music > 256u ? 256u : music);
}

void gwm_set_volume(gw_mixer *m, uint32_t voice, uint8_t volume)
{
    if (voice < GWM_VOICES) {
        m->voice[voice].volume = volume;
    }
}

int gwm_playing(const gw_mixer *m, uint32_t voice)
{
    return voice < GWM_VOICES && m->voice[voice].active;
}

/* Gets the next sample; when a block cannot be read, or at the end of a sound that does not
 * loop, stops and returns 0. */
static int32_t next_sample(gwm_voice *v)
{
    if (v->pos >= v->sound.sample_count) {
        if (!v->loop) {
            v->active = 0;
            return 0;
        }
        v->pos = v->sound.loop_start;
    }
    uint32_t per_block = GWA_SOUND_BLOCK_SAMPLES(v->sound.block_size);
    uint32_t in_block = v->pos % per_block;
    if (in_block == 0) {
        uint32_t off = v->sound.offset + (uint32_t)sizeof(gwa_sound) + v->pos / per_block * v->sound.block_size;
        uint32_t left = (v->sound.sample_count - v->pos + 1) / 2 + (uint32_t)sizeof(gwa_sound_block);
        uint32_t len = left < v->sound.block_size ? left : v->sound.block_size;
        if (v->sound.read(v->sound.ctx, off, v->block, len) != (int32_t)len) {
            v->active = 0;
            return 0;
        }
        gwa_sound_block h;
        memcpy(&h, v->block, sizeof(h));
        v->predictor = h.predictor;
        v->index = h.step_index > 88 ? 88 : h.step_index;
    }
    uint8_t byte = v->block[sizeof(gwa_sound_block) + in_block / 2];
    gw_adpcm_state st = {v->predictor, v->index};
    int16_t s = gw_adpcm_decode(&st, (in_block & 1u) ? (uint8_t)(byte >> 4) : (uint8_t)(byte & 0x0Fu));
    v->predictor = st.predictor;
    v->index = st.index;
    v->pos++;
    return s;
}

/* The next output sample of a voice. At original speed it is the next decoded sample; at a changed speed it
 * interpolates between s0 and s1 by phase and then advances by rate. */
static int32_t voice_sample(gwm_voice *v)
{
    if (v->rate == GWM_RATE_ONE) {
        return next_sample(v);
    }
    if (!v->primed) {
        v->s0 = (int16_t)next_sample(v);
        v->s1 = v->active ? (int16_t)next_sample(v) : 0;
        v->primed = 1;
    }
    /* Neighboring samples differ by at most 65535, and multiplying by the 16-bit phase would overflow 32 bits, so
     * multiply in 64 bits (one SMULL on Cortex-M7). Where 32 bits do not overflow the result is exactly the same. */
    int32_t out = v->s0 + (int32_t)(((int64_t)(v->s1 - v->s0) * (int64_t)(v->phase & 0xFFFFu)) >> 16);
    v->phase += v->rate;
    while (v->phase >= 0x10000u && v->active) {
        v->phase -= 0x10000u;
        v->s0 = v->s1;
        v->s1 = (int16_t)next_sample(v); /* at the end of the sound next_sample stops the voice and returns 0 */
    }
    return out;
}

/* Soft limiter: output is unchanged while |x| is at most MIX_KNEE (75% of full scale). The excess e is compressed to
 * MIX_KNEE + e*R / (e + R), where R is the room left to full scale: the closer to full scale, the stronger the
 * compression, and full scale is never reached. Reason: when several sounds add up past full scale, hard clipping
 * cuts the waveform into square corners, which sounds like harsh crackling; this gives a smooth saturation instead.
 * It only uses unsigned multiplication and division (the G&W computes it in the audio interrupt). */
#define MIX_KNEE 24576
static int16_t mix_limit(int32_t x)
{
    uint32_t a = (uint32_t)(x < 0 ? -x : x);
    if (a <= MIX_KNEE) {
        return (int16_t)x;
    }
    uint32_t e = a - MIX_KNEE, r = 32767u - MIX_KNEE;
    e = e > 400000u ? 400000u : e; /* the product stays within 32 bits */
    int32_t y = (int32_t)(MIX_KNEE + e * r / (e + r));
    return (int16_t)(x < 0 ? -y : y);
}

void gwm_render(gw_mixer *m, int16_t *out, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        int32_t sfx = 0, music = 0;
        for (uint32_t k = 0; k < GWM_VOICES; k++) {
            gwm_voice *v = &m->voice[k];
            if (v->active && !v->paused) {
                int32_t s = (voice_sample(v) * v->volume) >> 8;
                if (k == GWM_MUSIC_VOICE) {
                    music += s;
                } else {
                    sfx += s;
                }
            }
        }
        int32_t sum = ((sfx * m->sfx_gain) >> 8) + ((music * m->music_gain) >> 8);
        sum = (sum * m->master) >> 8;
        out[i] = mix_limit(sum);
    }
}
