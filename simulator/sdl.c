/* Host Runtime 的窗口模式：用 SDL3 显示画面、读键盘、播放声音。只在 gw run（不加 --headless）时编译进来。
 *
 * 按键见下面的 keys（docs/dev-platform.md 的“窗口按键”），掌机上没有的键按了不算；Esc 退出。 */
#define _POSIX_C_SOURCE 200809L /* fdopen、dup（联网对局的回复） */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#ifdef GW_HOST_SDL

#include "host.h"
#include "hal/hal.h"

#include "gw/gw_api.h"

#include <SDL3/SDL.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Z、X、A、S 的位置和掌机右手的四个键一样（下、右、左、上），J、K、U、I 是右手的另一套。 */
static const struct {
    SDL_Scancode key, also;
    uint32_t button;
} keys[] = {
    {SDL_SCANCODE_UP, SDL_SCANCODE_UP, GW_BUTTON_UP},
    {SDL_SCANCODE_DOWN, SDL_SCANCODE_DOWN, GW_BUTTON_DOWN},
    {SDL_SCANCODE_LEFT, SDL_SCANCODE_LEFT, GW_BUTTON_LEFT},
    {SDL_SCANCODE_RIGHT, SDL_SCANCODE_RIGHT, GW_BUTTON_RIGHT},
    {SDL_SCANCODE_X, SDL_SCANCODE_K, GW_BUTTON_A},
    {SDL_SCANCODE_Z, SDL_SCANCODE_J, GW_BUTTON_B},
    {SDL_SCANCODE_S, SDL_SCANCODE_I, GW_BUTTON_X},
    {SDL_SCANCODE_A, SDL_SCANCODE_U, GW_BUTTON_Y},
    {SDL_SCANCODE_Q, SDL_SCANCODE_Q, GW_BUTTON_L1},
    {SDL_SCANCODE_W, SDL_SCANCODE_W, GW_BUTTON_R1},
    {SDL_SCANCODE_1, SDL_SCANCODE_1, GW_BUTTON_L2},
    {SDL_SCANCODE_2, SDL_SCANCODE_2, GW_BUTTON_R2},
    {SDL_SCANCODE_RETURN, SDL_SCANCODE_RETURN, GW_BUTTON_START},
    {SDL_SCANCODE_RSHIFT, SDL_SCANCODE_BACKSPACE, GW_BUTTON_SELECT},
};

static uint32_t read_buttons(void)
{
    const bool *k = SDL_GetKeyboardState(NULL);
    uint32_t b = 0;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++) {
        if (k[keys[i].key] || k[keys[i].also]) b |= keys[i].button;
    }
    return b & hal_device_info()->buttons;
}

/* 联网对局（gw run --online，tools/cli/online.go）：网络在 gw 里，这里只跑 gw 给的帧。
 * 标准输入，一行一条：  f <席位 0 的按键> <席位 1 的按键> ...（十六进制）  运行一帧
 *                       q                                                 结束
 * 标准输出，一行一条：  k <本机的按键>       每个显示帧一次
 *                       c <次数> <哈希链>    状态哈希变了时（gw_match_check）
 *                       r <gw_match_result 的十六进制>  游戏报了结果以后，每个显示帧一次
 *                       x                    关了窗口（gw 当作退出这局） */
static int online_loop(SDL_Window *win, SDL_Renderer *ren, SDL_Texture *tex, SDL_AudioStream *stream, int w, int h, const host_config *cfg)
{
    fcntl(0, F_SETFL, fcntl(0, F_GETFL, 0) | O_NONBLOCK);
    /* 回复走原来的标准输出；游戏的 printf 改到标准错误，不会混进回复。 */
    FILE *reply = fdopen(dup(1), "w");
    if (reply == NULL || dup2(2, 1) < 0) {
        return 3;
    }
    SDL_SetWindowTitle(win, "gwgo - online");
    static char in[1 << 16];
    size_t used = 0;
    static uint16_t queue[256][GW_MAX_SEATS];
    uint32_t head = 0, tail = 0, last_count = 0;
    uint32_t fps = cfg->fps == 30 ? 30 : 60, seats = cfg->match->seats;
    static int16_t samples[22050 / 30 + 1];
    int running = 1;
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT || (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE)) {
                running = 0;
            }
        }
        ssize_t n = read(0, in + used, sizeof in - 1 - used);
        if (n == 0) {
            running = 0; /* gw 关了管道 */
        } else if (n > 0) {
            used += (size_t)n;
        }
        in[used] = '\0';
        char *line = in, *nl;
        while ((nl = strchr(line, '\n')) != NULL) {
            *nl = '\0';
            if (line[0] == 'q') {
                running = 0;
            } else if (line[0] == 'f' && tail - head < 256u) {
                char *p = line + 1;
                for (uint32_t s = 0; s < GW_MAX_SEATS; s++) {
                    queue[tail % 256u][s] = s < seats ? (uint16_t)strtoul(p, &p, 16) : 0;
                }
                tail++;
            }
            line = nl + 1;
        }
        used -= (size_t)(line - in);
        memmove(in, line, used);
        int ran = 0;
        for (; head != tail && ran < 8; head++, ran++) { /* 落后时一次追几帧 */
            host_frame_seats(queue[head % 256u]);
            uint32_t f = host_frames() - 1, k = (f + 1) * 22050 / fps - f * 22050 / fps;
            host_audio(samples, k);
            if (stream != NULL && SDL_GetAudioStreamQueued(stream) < 22050 * 2 / 10) {
                SDL_PutAudioStreamData(stream, samples, (int)(k * sizeof(int16_t)));
            }
        }
        fprintf(reply, "k %x\n", (unsigned)read_buttons());
        host_online_report(reply, &last_count);
        if (ran > 0) {
            SDL_UpdateTexture(tex, NULL, host_framebuffer(), w * 4);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            SDL_RenderClear(ren);
            SDL_RenderTexture(ren, tex, NULL, NULL);
        }
        SDL_RenderPresent(ren);
        SDL_DelayNS(1000000000u / 120u); /* 显示帧比节点的帧勤一点，按键早一点发出去 */
    }
    fprintf(reply, "x\n");
    fflush(reply);
    host_shutdown();
    if (stream != NULL) {
        SDL_DestroyAudioStream(stream);
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    (void)h;
    return 0;
}

int host_window_main(const host_config *cfg, uint32_t max_frames, uint32_t shot_frame, const char *shot_path)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    /* 屏幕的像素数来自设备描述文件；小屏幕的窗口放大 2 倍。 */
    int w = (int)host_width(), h = (int)host_height(), zoom = w <= 400 ? 2 : 1;
    SDL_Window *win = SDL_CreateWindow("gwgo", w * zoom, h * zoom, SDL_WINDOW_RESIZABLE);
    SDL_Renderer *ren = win != NULL ? SDL_CreateRenderer(win, NULL) : NULL;
    SDL_Texture *tex = ren != NULL ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                       w, h)
                                   : NULL;
    if (tex == NULL) {
        fprintf(stderr, "cannot create window: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
    SDL_SetRenderLogicalPresentation(ren, w, h, SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);

    /* 没有声音设备时照常运行，只是没有声音。 */
    SDL_AudioStream *stream = NULL;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, 22050};
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (stream != NULL) {
            SDL_ResumeAudioStreamDevice(stream);
        }
    }
    if (stream == NULL) {
        fprintf(stderr, "audio unavailable: %s\n", SDL_GetError());
    }

    if (host_init(cfg) != 0) {
        SDL_Quit();
        return 1;
    }
    if (cfg->online) {
        return online_loop(win, ren, tex, stream, w, h, cfg);
    }
    uint32_t fps = cfg->fps == 30 ? 30 : 60;
    uint64_t start = SDL_GetTicksNS();
    int running = 1, rc = 0;
    static int16_t samples[22050 / 30 + 1];
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT ||
                (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE)) {
                running = 0;
            }
        }
        uint32_t f = host_frames();
        if (host_frame(read_buttons())) {
            running = 0;
        }
        uint32_t n = (f + 1) * 22050 / fps - f * 22050 / fps;
        host_audio(samples, n);
        /* 声音积压超过 0.1 秒时丢掉这一帧的声音，避免越来越滞后。 */
        if (stream != NULL && SDL_GetAudioStreamQueued(stream) < 22050 * 2 / 10) {
            SDL_PutAudioStreamData(stream, samples, (int)(n * sizeof(int16_t)));
        }
        SDL_UpdateTexture(tex, NULL, host_framebuffer(), w * 4);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        SDL_RenderTexture(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        if (shot_frame != 0 && host_frames() == shot_frame && host_write_frame(shot_path) != 0) {
            fprintf(stderr, "cannot write %s\n", shot_path);
            rc = 1;
        }
        if (max_frames != 0 && host_frames() >= max_frames) {
            running = 0;
        }
        uint64_t next = start + (uint64_t)host_frames() * 1000000000u / fps;
        uint64_t now = SDL_GetTicksNS();
        if (next > now) {
            SDL_DelayNS(next - now);
        }
    }
    host_shutdown();
    if (stream != NULL) {
        SDL_DestroyAudioStream(stream);
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return rc;
}

#endif
