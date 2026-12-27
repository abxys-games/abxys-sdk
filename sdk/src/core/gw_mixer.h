/* Mixer: 8 sound effect voices plus 1 music voice, mono, 16-bit, 22050 Hz. It only uses integer arithmetic, so
 * results are reproducible bit for bit.
 * Shared by the Host Runtime and the firmware; the firmware calls gwm_render in the audio DMA interrupt.
 * Sound data is read block by block through the read callback: sound effects are in memory, music is streamed
 * from the game package. */
#ifndef GW_MIXER_H
#define GW_MIXER_H

#include "gw/gwa.h"

#define GWM_SFX_VOICES  8
#define GWM_MUSIC_VOICE 8
#define GWM_VOICES      9

/* Reads len bytes at offset of the sound data; returns the number of bytes actually read, negative on error. */
typedef int32_t (*gwm_read_fn)(void *ctx, uint32_t offset, void *buf, uint32_t len);

/* A sound asset. offset is the position of the gwa_sound header in the data source. */
typedef struct gwm_sound {
    gwm_read_fn read;
    void *ctx;
    uint32_t offset;
    uint32_t sample_count;
    uint32_t loop_start;   /* the sample to return to at the end when looping (at a block boundary);
                            * 0 loops from the start */
    uint16_t block_size;
    uint16_t kind;
} gwm_sound;

typedef struct gwm_voice {
    gwm_sound sound;
    uint32_t pos;          /* the next sample to decode */
    int32_t predictor;
    int32_t index;
    uint32_t rate;         /* playback speed, 16.16: GWM_RATE_ONE is the original speed, twice
                            * that is an octave higher */
    uint32_t phase;        /* position between two samples at a changed speed, low 16 bits */
    int16_t s0, s1;        /* the two samples being interpolated at a changed speed */
    uint8_t volume;        /* 0..255 */
    uint8_t active;
    uint8_t loop;
    uint8_t paused;
    uint8_t primed;        /* s0 and s1 have been fetched */
    uint8_t block[GWA_SOUND_BLOCK];
} gwm_voice;

#define GWM_RATE_ONE 65536u
#define GWM_RATE_MIN (GWM_RATE_ONE / 4u) /* two octaves lower */
#define GWM_RATE_MAX (GWM_RATE_ONE * 4u) /* two octaves higher */

typedef struct gw_mixer {
    gwm_voice voice[GWM_VOICES];
    uint8_t master;        /* 0..255, default 255 */
    uint16_t sfx_gain;     /* gain of the sum of the 8 sound effect voices, 0..256; 256 leaves it unchanged (SFX
                            * in the system settings) */
    uint16_t music_gain;   /* gain of the music voice, 0..256 (Music in the system settings) */
} gw_mixer;

/* Reads and checks the header and fills in sound. Returns -1 when the data is invalid. */
int gwm_sound_open(gwm_sound *sound, gwm_read_fn read, void *ctx, uint32_t offset);

void gwm_init(gw_mixer *m);
/* Plays sound on voice from the start, replacing the sound that was there. Ignored when voice is out of range. */
void gwm_play(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop);
void gwm_stop(gw_mixer *m, uint32_t voice);
void gwm_set_master(gw_mixer *m, uint8_t volume);
/* Separate gains for sound effects and music (0..256; 256 leaves the sound unchanged, larger values count as 256),
 * multiplied in before the master volume. */
void gwm_set_gains(gw_mixer *m, uint32_t sfx, uint32_t music);
/* Starts playing from the block that holds sample start (a block is the smallest unit that can be decoded on its own,
 * GWA_SOUND_BLOCK_SAMPLES samples each) at speed rate (clamped to GWM_RATE_MIN..GWM_RATE_MAX). At original speed the
 * output is the decoded samples. At a changed speed it interpolates linearly between two neighboring samples: output
 * = s0 + ((s1 - s0) * fraction >> 16). */
void gwm_play_at(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start);
/* Changes the playback speed of a voice; a sound that is playing changes immediately. */
void gwm_set_rate(gw_mixer *m, uint32_t voice, uint32_t rate);
/* Pauses or resumes a voice: while paused it outputs nothing and does not advance, and it resumes where it was. */
void gwm_pause(gw_mixer *m, uint32_t voice, int paused);
/* Changes the volume of a voice; a sound that is playing changes immediately. Later gwm_play calls
 * use their own volume. */
void gwm_set_volume(gw_mixer *m, uint32_t voice, uint8_t volume);
int gwm_playing(const gw_mixer *m, uint32_t voice);
/* Generates n output samples: the samples of each voice are multiplied by its volume; the sum of the sound effect
 * voices is multiplied by the effects gain and the music by the music gain; the two are added and multiplied by the
 * master volume, and what goes past 16 bits is soft-limited. With both gains at 256 this is the sum of all voices
 * times the master volume. */
void gwm_render(gw_mixer *m, int16_t *out, uint32_t n);

#endif
