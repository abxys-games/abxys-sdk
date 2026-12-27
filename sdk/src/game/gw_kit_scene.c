/* Kit: scenes (see gw/kit/scene.h). */
#include "gw/gw.h"

static void enter(gw_scenes *s, const gw_scene *next)
{
    s->current = next;
    s->pending = NULL;
    s->frames = 0;
    if (next != NULL && next->enter != NULL) {
        next->enter();
    }
}

void gw_scenes_start(gw_scenes *s, const gw_scene *first)
{
    s->transition.phase = 0;
    enter(s, first);
}

void gw_scenes_go(gw_scenes *s, const gw_scene *next, uint32_t kind, uint32_t frames)
{
    if (gw_transition_active(&s->transition) || s->pending != NULL) {
        return;
    }
    s->pending = next;
    if (frames != 0) {
        gw_transition_start(&s->transition, kind, frames, GW_BLACK);
    }
}

void gw_scenes_update(gw_scenes *s)
{
    if (gw_transition_active(&s->transition)) {
        if (gw_transition_step(&s->transition)) {
            enter(s, s->pending);
        }
        return;
    }
    if (s->pending != NULL) {
        enter(s, s->pending); /* without a transition: switch at once, and the new scene starts with the next frame */
        return;
    }
    if (s->current != NULL && s->current->update != NULL) {
        s->current->update();
    }
    s->frames++;
}

void gw_scenes_render(gw_scenes *s)
{
    gw_transition_clip(&s->transition);
    if (s->current != NULL && s->current->render != NULL) {
        s->current->render();
    }
    gw_transition_draw(&s->transition);
}
