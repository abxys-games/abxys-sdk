/* Kit, scenes: write each screen, such as title, play, pause and results, as one scene; switching between them comes
 * with a transition.
 *     static void title_update(void) {
 *         if (gw_pressed() & GW_BUTTON_START) gw_scenes_go(&scenes, &play, GW_TRANS_FADE, 12);
 *     }
 *     static const gw_scene title = {title_enter, title_update, title_render};
 *     static gw_scenes scenes;
 *     void game_init(void)   { gw_scenes_start(&scenes, &title); }
 *     void game_update(void) { gw_scenes_update(&scenes); }
 *     void game_render(void) { gw_scenes_render(&scenes); }
 * During a transition, update of the scene is not called (the picture stands still and buttons do nothing); the scene
 * changes in the frame where the screen is fully covered. */
#ifndef GW_KIT_SCENE_H
#define GW_KIT_SCENE_H

#include "../gw_api.h"
#include "fx.h"

GW_EXTERN_C_BEGIN

typedef struct gw_scene {
    void (*enter)(void);         /* Called once when the scene is entered (can be NULL) */
    void (*update)(void);
    void (*render)(void);
} gw_scene;

typedef struct gw_scenes {
    const gw_scene *current, *pending;
    uint32_t frames;             /* Number of frames since entering the current scene */
    gw_transition transition;
} gw_scenes;

void gw_scenes_start(gw_scenes *s, const gw_scene *first);
/* Change to next: if frames is 0, it changes directly in the next frame; otherwise with the transition kind
 * (GW_TRANS_*), using this many frames each for covering and uncovering. Does nothing if called during a transition. */
void gw_scenes_go(gw_scenes *s, const gw_scene *next, uint32_t kind, uint32_t frames);
void gw_scenes_update(gw_scenes *s);
void gw_scenes_render(gw_scenes *s);
static inline int gw_scenes_is(const gw_scenes *s, const gw_scene *scene) { return s->current == scene; }
static inline uint32_t gw_scenes_frames(const gw_scenes *s) { return s->frames; }

GW_EXTERN_C_END

#endif
