/* Music stream. The mixer reads ADPCM data block by block in the audio interrupt, where the TF card cannot be
 * accessed. So the main loop reads the following blocks ahead from the game package into a queue (16 blocks, about
 * 0.37 s), and the interrupt only takes data from the queue. Normally the queue is filled while waiting for the
 * screen refresh (stream_idle, handed to hal_display_idle), which takes no time from the game's frame: reading a
 * block takes about 4 ms on the G&W, and counted in the frame it would easily make it late. stream_service, called
 * every frame, is the fallback when there is not enough idle time. When the queue is empty a block of silence is
 * output, and at the next fill the main loop jumps to the position the interrupt is asking for. Each stream_open
 * takes a new number, so reads for the old music do not touch the new queue. */
#ifndef GWGO_STREAM_H
#define GWGO_STREAM_H

#include <stdint.h>

#include "gw_mixer.h"
#include "hal/hal.h"

/* Opens the sound at offset in f (the position of the gwa_sound header), reads ahead from the block that holds sample
 * start, and fills in sound for the mixer. *start is changed to the sample where playback really starts (the
 * beginning of the block; 0 when it is past the end of the sound). When looping, playback returns to the loop point
 * marked in the sound.
 * Opening reads only the first 2 blocks (about 45 ms); the rest is filled in idle time and by stream_service in later
 * frames. Reason: less card reading in the frame that changes the music.
 * Returns 0 on success, -1 when the data is invalid. */
int stream_open(hal_file *f, uint32_t offset, int loop, uint32_t *start, gwm_sound *sound);
/* Reads only the header: fills in the length and loop point of sound and changes *start to the start position
 * stream_open would give, without touching the stream that is playing. Frames recomputed after a rollback in online
 * play (docs/netplay.md) use it to keep track of the music. Return value as for stream_open. */
int stream_probe(hal_file *f, uint32_t offset, uint32_t *start, gwm_sound *sound);
/* The fallback, called every frame by the main loop: reads 1 block when the queue is half full or less, 4 blocks when
 * it is nearly empty, and does not read the card when there is more. */
void stream_service(void);
/* Called while waiting for the screen refresh: reads 1 block; returns 1 when more can be read. */
int stream_idle(void);
/* Stops reading ahead (called when the game exits). */
void stream_close(void);
/* How many times the queue was empty when the interrupt asked for data. */
uint32_t stream_underruns(void);

#endif
