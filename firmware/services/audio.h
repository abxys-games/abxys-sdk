/* 音频服务：混音器（sdk/src/core/gw_mixer.c）在 DMA 中断里运行，22050Hz 单声道。
 * 主循环发命令（播放、停止、主音量），命令进队列，由中断在下一次填缓冲时生效；
 * 测试可以把命令排到某个确定的采样位置上，结果与桌面逐采样一致。 */
#ifndef GWGO_AUDIO_SERVICE_H
#define GWGO_AUDIO_SERVICE_H

#include <stdint.h>

#include "gw_mixer.h"

#define AUDIO_RATE 22050u
#define AUDIO_ASAP 0xFFFFFFFFu /* 命令在下一次填缓冲时生效 */

int audio_start(void);
void audio_stop(void);
/* 休眠用：停掉输出，返回之前是否在播放；audio_resume 按原来的混音状态继续。 */
int audio_suspend(void);
int audio_resume(void);

/* 在采样位置 at（从 audio_start 起计数）之前生效；at 为 AUDIO_ASAP 时尽快生效。队列满时返回 -1。 */
int audio_play(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop);
/* 同上，另给播放速度（16.16，GWM_RATE_ONE 是原速）和起播的采样位置（取到所在块的开头）。 */
int audio_play_at(uint32_t at, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start);
int audio_stop_voice(uint32_t at, uint32_t voice);
/* 在采样位置 at 改一路的播放速度，或者暂停、继续这一路。 */
int audio_voice_rate(uint32_t at, uint32_t voice, uint32_t rate);
int audio_voice_pause(uint32_t at, uint32_t voice, int paused);
int audio_master(uint32_t at, uint8_t volume);
/* 音效和音乐分别的增益（0..256，256 是不变）：系统设置的 SFX 和 Music（settings_sfx_gain、settings_music_gain）。 */
int audio_gains(uint32_t at, uint32_t sfx, uint32_t music);
/* 在采样位置 at 改一路的音量（正在播放的声音立即生效）。 */
int audio_voice_volume(uint32_t at, uint32_t voice, uint8_t volume);

/* 混音器当前生效的主音量。 */
uint8_t audio_master_now(void);
/* 已经生成的采样数。 */
uint32_t audio_position(void);
/* 测试用：把之后生成的采样依次复制到 buf，满 n 个为止。 */
void audio_capture(int16_t *buf, uint32_t n);
uint32_t audio_captured(void);

#endif
