/* 混音器：8 路音效加 1 路音乐，单声道 16 位 22050Hz，只用整数运算，结果可逐位复现。
 * Host Runtime 和固件共用；固件在音频 DMA 中断里调用 gwm_render。
 * 声音数据通过 read 回调按块读取：音效在内存里，音乐从游戏包流式读取。 */
#ifndef GW_MIXER_H
#define GW_MIXER_H

#include "gw/gwa.h"

#define GWM_SFX_VOICES  8
#define GWM_MUSIC_VOICE 8
#define GWM_VOICES      9

/* 从声音数据的 offset 处读 len 字节，返回实际读到的字节数，出错返回负数。 */
typedef int32_t (*gwm_read_fn)(void *ctx, uint32_t offset, void *buf, uint32_t len);

/* 一个声音资源。offset 是 gwa_sound 文件头在数据源里的位置。 */
typedef struct gwm_sound {
    gwm_read_fn read;
    void *ctx;
    uint32_t offset;
    uint32_t sample_count;
    uint32_t loop_start;   /* 循环播放时播完后回到的采样序号（整块的边界）；0 是从头循环 */
    uint16_t block_size;
    uint16_t kind;
} gwm_sound;

typedef struct gwm_voice {
    gwm_sound sound;
    uint32_t pos;          /* 下一个要解码的采样序号 */
    int32_t predictor;
    int32_t index;
    uint32_t rate;         /* 播放速度，16.16：GWM_RATE_ONE 是原速，两倍是高八度 */
    uint32_t phase;        /* 变速播放时两个采样之间的位置，低 16 位 */
    int16_t s0, s1;        /* 变速播放时正在插值的两个采样 */
    uint8_t volume;        /* 0..255 */
    uint8_t active;
    uint8_t loop;
    uint8_t paused;
    uint8_t primed;        /* s0、s1 已经取好 */
    uint8_t block[GWA_SOUND_BLOCK];
} gwm_voice;

#define GWM_RATE_ONE 65536u
#define GWM_RATE_MIN (GWM_RATE_ONE / 4u) /* 低两个八度 */
#define GWM_RATE_MAX (GWM_RATE_ONE * 4u) /* 高两个八度 */

typedef struct gw_mixer {
    gwm_voice voice[GWM_VOICES];
    uint8_t master;        /* 0..255，默认 255 */
    uint16_t sfx_gain;     /* 音效 8 路之和的增益，0..256，256 是不变（系统设置的 SFX） */
    uint16_t music_gain;   /* 音乐那一路的增益，0..256（系统设置的 Music） */
} gw_mixer;

/* 读取并校验文件头，填好 sound。数据不合法时返回 -1。 */
int gwm_sound_open(gwm_sound *sound, gwm_read_fn read, void *ctx, uint32_t offset);

void gwm_init(gw_mixer *m);
/* 在 voice 上从头播放 sound，原来的声音被替换。voice 越界时忽略。 */
void gwm_play(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop);
void gwm_stop(gw_mixer *m, uint32_t voice);
void gwm_set_master(gw_mixer *m, uint8_t volume);
/* 音效和音乐分别的增益（0..256，256 是不变，超出的按 256 算），在主音量之前乘。 */
void gwm_set_gains(gw_mixer *m, uint32_t sfx, uint32_t music);
/* 从第 start 个采样所在的块开始播放（块是独立解码的最小单位，每块 GWA_SOUND_BLOCK_SAMPLES 个采样），
 * 速度是 rate（超出 GWM_RATE_MIN..GWM_RATE_MAX 的按两端算）。原速时输出的就是解码出的采样；
 * 变速时在相邻两个采样之间线性插值：输出 = s0 + ((s1 − s0) × 小数位置 >> 16)。 */
void gwm_play_at(gw_mixer *m, uint32_t voice, const gwm_sound *sound, uint8_t volume, int loop, uint32_t rate, uint32_t start);
/* 改一路的播放速度，正在播放的声音立即生效。 */
void gwm_set_rate(gw_mixer *m, uint32_t voice, uint32_t rate);
/* 暂停或继续一路：暂停时不输出也不前进，继续时从原处接着播。 */
void gwm_pause(gw_mixer *m, uint32_t voice, int paused);
/* 改一路的音量，正在播放的声音立即生效；之后的 gwm_play 用它自己的 volume 参数。 */
void gwm_set_volume(gw_mixer *m, uint32_t voice, uint8_t volume);
int gwm_playing(const gw_mixer *m, uint32_t voice);
/* 生成 n 个输出采样：各路采样乘以各自音量；音效各路相加后乘音效增益，音乐乘音乐增益，两者相加再乘主音量，
 * 超出 16 位的部分软限幅。增益都是 256 时就是各路相加再乘主音量。 */
void gwm_render(gw_mixer *m, int16_t *out, uint32_t n);

#endif
