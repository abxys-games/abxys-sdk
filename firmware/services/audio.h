/* Audio service: the mixer (sdk/src/core/gw_mixer.c) runs in the DMA interrupt, 22050 Hz mono.
 * The main loop sends commands (play, stop, master volume) into a queue, and the interrupt applies them the next
 * time it fills the buffer. Tests can schedule a command at an exact sample position, with results that match the
 * desktop sample by sample. */
#ifndef GWGO_AUDIO_SERVICE_H
#define GWGO_AUDIO_SERVICE_H

#include <stdint.h>

#include "gw_mixer.h"

#define AUDIO_RATE 22050u
#define AUDIO_ASAP 0xFFFFFFFFu /* the command takes effect at the next buffer fill */

int audio_start(void);
void audio_stop(void);
/* For sleep: stops the output and returns whether it was playing; audio_resume continues from the same mixer state. */
int audio_suspend(void);
int audio_resume(void);

/* Takes effect before sample position at (counted from audio_start); with AUDIO_ASAP, as soon as possible. Returns -1
 * when the queue is full. */
int audio_play(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop);
/* Same, with a playback speed (16.16; GWM_RATE_ONE is the original speed) and a start sample (moved back to the
 * beginning of its block). */
int audio_play_at(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start);
int audio_stop_voice(uint32_t at, uint32_t voice);
/* Changes the playback speed of a voice, or pauses or resumes it, at sample position at. */
int audio_voice_rate(uint32_t at, uint32_t voice, uint32_t rate);
int audio_voice_pause(uint32_t at, uint32_t voice, int paused);
int audio_master(uint32_t at, uint8_t volume);
/* Separate gains for sound effects and music (0..256; 256 leaves the sound unchanged): SFX and Music in the system
 * settings (settings_sfx_gain, settings_music_gain). */
int audio_gains(uint32_t at, uint32_t sfx, uint32_t music);
/* Changes the volume of a voice at sample position at (a sound that is playing changes immediately). */
int audio_voice_volume(uint32_t at, uint32_t voice, uint8_t volume);

/* The master volume the mixer is using now. */
uint8_t audio_master_now(void);
/* The number of samples generated so far. */
uint32_t audio_position(void);
/* For tests: copies the samples generated from now on to buf, until there are n of them. */
void audio_capture(int16_t *buf, uint32_t n);
uint32_t audio_captured(void);

#endif
