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
    /* 循环点按块存放（见 gwa.h）；超出声音长度的当作从头循环。 */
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
            v->primed = 0; /* 从原速换到变速：重新取插值用的两个采样 */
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

/* 取下一个采样；读块失败或播完（不循环）时停止并返回 0。 */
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

/* 一路的下一个输出采样。原速时就是解码出的下一个采样；变速时在 s0、s1 之间按 phase 插值，再前进 rate。 */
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
    /* 相邻采样最多差 65535，再乘 16 位的相位会超出 32 位：按 64 位乘（Cortex-M7 上是一条 SMULL），
     * 没溢出时的结果和 32 位算的完全相同。 */
    int32_t out = v->s0 + (int32_t)(((int64_t)(v->s1 - v->s0) * (int64_t)(v->phase & 0xFFFFu)) >> 16);
    v->phase += v->rate;
    while (v->phase >= 0x10000u && v->active) {
        v->phase -= 0x10000u;
        v->s0 = v->s1;
        v->s1 = (int16_t)next_sample(v); /* 播完时 next_sample 把这一路停掉并返回 0 */
    }
    return out;
}

/* 软限幅：|x| 不超过 MIX_KNEE（满幅的 75%）时原样输出；超出的部分 e 压成 MIX_KNEE + e·R / (e + R)
 * （R 是到满幅的余量），越接近满幅压得越狠、永远到不了满幅。原因：几路声音叠在一起超过满幅时，硬削顶会把波形
 * 截成方角，听起来是刺耳的破音；这样压出来的是圆滑的饱和。只用无符号的乘除（G&W 在音频中断里算）。 */
#define MIX_KNEE 24576
static int16_t mix_limit(int32_t x)
{
    uint32_t a = (uint32_t)(x < 0 ? -x : x);
    if (a <= MIX_KNEE) {
        return (int16_t)x;
    }
    uint32_t e = a - MIX_KNEE, r = 32767u - MIX_KNEE;
    e = e > 400000u ? 400000u : e; /* 乘积不超过 32 位 */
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
