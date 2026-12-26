/* 工具库·场景：标题、游戏、暂停、结算这些界面各写成一个场景，切换时自动带转场。
 *     static void title_update(void) { if (gw_pressed() & GW_BUTTON_START) gw_scenes_go(&scenes, &play, GW_TRANS_FADE, 12); }
 *     static const gw_scene title = {title_enter, title_update, title_render};
 *     static gw_scenes scenes;
 *     void game_init(void)   { gw_scenes_start(&scenes, &title); }
 *     void game_update(void) { gw_scenes_update(&scenes); }
 *     void game_render(void) { gw_scenes_render(&scenes); }
 * 转场期间不调用场景的 update（画面停住，按键不起作用），换场景发生在屏幕盖满的那一帧。 */
#ifndef GW_KIT_SCENE_H
#define GW_KIT_SCENE_H

#include "../gw_api.h"
#include "fx.h"

GW_EXTERN_C_BEGIN

typedef struct gw_scene {
    void (*enter)(void);         /* 换进来时调一次（可以为 NULL） */
    void (*update)(void);
    void (*render)(void);
} gw_scene;

typedef struct gw_scenes {
    const gw_scene *current, *pending;
    uint32_t frames;             /* 进入当前场景后过了几帧 */
    gw_transition transition;
} gw_scenes;

void gw_scenes_start(gw_scenes *s, const gw_scene *first);
/* 换到 next：frames 为 0 时下一帧直接换，否则按 kind（GW_TRANS_*）转场，盖上和揭开各 frames 帧。转场中再调用不起作用。 */
void gw_scenes_go(gw_scenes *s, const gw_scene *next, uint32_t kind, uint32_t frames);
void gw_scenes_update(gw_scenes *s);
void gw_scenes_render(gw_scenes *s);
static inline int gw_scenes_is(const gw_scenes *s, const gw_scene *scene) { return s->current == scene; }
static inline uint32_t gw_scenes_frames(const gw_scenes *s) { return s->frames; }

GW_EXTERN_C_END

#endif
