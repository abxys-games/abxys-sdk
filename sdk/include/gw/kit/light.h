/* Kit, lighting: dark places get the ambient color, and the scene shows where the lights reach. There are two methods,
 * chosen by the effect level:
 *   Effect level 2 and above: an off-screen canvas is the mask; each light brightens the mask in 4 rings, and at the
 *     end the mask is multiplied onto the screen (GW_BLEND_MULTIPLY). Soft edges, and the darkened scene is visible in
 *     dark places;
 *   Effect level 1 (G&W), or no mask (mask is 0): everything outside the circles of light is filled with the ambient
 *     color, row by row. Hard edges (the ring at the edge is filled on every other row), and nothing is visible in dark
 *     places. Reason: multiplying the whole screen would take about 60% of the draw budget on G&W, filling directly
 *     takes only about 20%, and it needs no heap.
 *
 *     static gw_handle mask;
 *     // in game_init:
 *     mask = gw_effects() >= GW_EFFECTS_ENHANCED ? gw_canvas(gw_width(), gw_height()) : 0;
 *     // after drawing the scene, before drawing the interface:
 *     gw_light_begin(mask, GW_RGB(40, 40, 70));   // ambient light: the darker, the blacker
 *     gw_light_add(mask, hero_x - cam_x, hero_y - cam_y, 60, GW_RGB(255, 230, 180));
 *     gw_light_apply(mask);
 *
 * Without a mask there can be at most 16 lights, and more are ignored. The coordinates of a light are screen
 * coordinates (subtract the camera); the color of a light only matters with a mask. */
#ifndef GW_KIT_LIGHT_H
#define GW_KIT_LIGHT_H

#include "../gw_api.h"

GW_EXTERN_C_BEGIN

/* Fill the mask with the color of the ambient light. */
void gw_light_begin(gw_handle mask, gw_color ambient);
/* Add a light with the given radius at (x, y) of the mask: brightest at the center (color), getting darker outwards;
 * several lights on top of each other are brighter. */
void gw_light_add(gw_handle mask, int32_t x, int32_t y, int32_t radius, gw_color color);
/* Draw the dark places onto the screen; afterwards the blend mode is overwriting and the drawing origin is (0, 0). */
void gw_light_apply(gw_handle mask);

GW_EXTERN_C_END

#endif
