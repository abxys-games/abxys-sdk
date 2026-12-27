/* Kit, camera and parallax: the camera follows the hero (dead zone, smoothing, stays inside the world); before drawing
 * the world, set it as the drawing origin.
 *     static gw_camera cam;
 *     gw_camera_init(&cam, gw_width(), gw_height(), world_w, world_h);   // in game_init
 *     gw_camera_follow(&cam, hero_x, hero_y);   // in game_update: the center of the hero (pixels)
 *     gw_camera_apply(&cam, 0, 0);              // in game_render before drawing the world;
 *                                               // gw_set_origin(0, 0) before drawing the interface
 * The view of the camera has the size of the screen: on the modern profile the device gives the width, so a wider
 * screen shows more of the world, while the rules by which the camera follows stay the same.
 * Parallax: distant backgrounds move more slowly than the camera; gw_parallax computes their scroll offset for
 * scroll_x/scroll_y of gw_tile_layer. */
#ifndef GW_KIT_CAMERA_H
#define GW_KIT_CAMERA_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

typedef struct gw_camera {
    gw_fixed x, y;               /* Position of the top left corner of the view in the world (16.16) */
    int32_t view_w, view_h;      /* Size of the view (pixels), normally the size of the screen */
    int32_t world_w, world_h;    /* Size of the world; the camera does not leave it (a world smaller than the view is
                                  * centered) */
    int32_t dead_w, dead_h;      /* Dead zone: the camera does not move while the target moves inside a box of this size
                                  * in the middle of the view; by default 1/4 of the view width and 1/3 of the view
                                  * height */
    gw_fixed smooth;             /* Each frame, move by this fraction of the remaining distance to the target position
                                  * (16.16; 0 or GW_FX_ONE goes there at once); 0.25 by default */
} gw_camera;

void gw_camera_init(gw_camera *c, int32_t view_w, int32_t view_h, int32_t world_w, int32_t world_h);
/* Keep (tx, ty) (pixels) inside the dead zone; call it once per frame. */
void gw_camera_follow(gw_camera *c, int32_t tx, int32_t ty);
/* Put (tx, ty) in the middle of the view at once (when a level starts or the player respawns). */
void gw_camera_center(gw_camera *c, int32_t tx, int32_t ty);
static inline int32_t gw_camera_x(const gw_camera *c) { return c->x >> 16; }
static inline int32_t gw_camera_y(const gw_camera *c) { return c->y >> 16; }
/* Set the drawing origin, so that everything after it is drawn in world coordinates; dx and dy are an extra offset
 * (screen shake). */
void gw_camera_apply(const gw_camera *c, int32_t dx, int32_t dy);
/* Scroll offset of a parallax layer: the camera position times factor (16.16; GW_FX(0.5) is half the speed, 0 does not
 * move). */
void gw_parallax(const gw_camera *c, gw_fixed factor_x, gw_fixed factor_y, int32_t *scroll_x, int32_t *scroll_y);

GW_EXTERN_C_END

#endif
