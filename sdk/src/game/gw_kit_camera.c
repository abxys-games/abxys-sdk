/* Kit: camera and parallax (see gw/kit/camera.h). */
#include "gw/gw.h"

/* The valid range of the camera's top-left corner: centered when the world is smaller than the view. */
static gw_fixed clamp_axis(gw_fixed v, int32_t view, int32_t world)
{
    if (world <= view) {
        return gw_fx_from_int((world - view) / 2);
    }
    if (v < 0) {
        return 0;
    }
    return v > gw_fx_from_int(world - view) ? gw_fx_from_int(world - view) : v;
}

void gw_camera_init(gw_camera *c, int32_t view_w, int32_t view_h, int32_t world_w, int32_t world_h)
{
    c->x = c->y = 0;
    c->view_w = view_w;
    c->view_h = view_h;
    c->world_w = world_w;
    c->world_h = world_h;
    c->dead_w = view_w / 4;
    c->dead_h = view_h / 3;
    c->smooth = GW_FX(0.25);
    c->x = clamp_axis(0, view_w, world_w);
    c->y = clamp_axis(0, view_h, world_h);
}

void gw_camera_center(gw_camera *c, int32_t tx, int32_t ty)
{
    c->x = clamp_axis(gw_fx_from_int(tx - c->view_w / 2), c->view_w, c->world_w);
    c->y = clamp_axis(gw_fx_from_int(ty - c->view_h / 2), c->view_h, c->world_h);
}

/* One axis: when the target leaves the dead zone, the camera is pushed toward it and then approaches by smooth. */
static gw_fixed follow_axis(gw_fixed cur, int32_t target, int32_t view, int32_t dead, int32_t world, gw_fixed smooth)
{
    int32_t left = gw_fx_floor(cur) + (view - dead) / 2, right = left + dead;
    gw_fixed want = cur;
    if (target < left) {
        want = cur - gw_fx_from_int(left - target);
    } else if (target > right) {
        want = cur + gw_fx_from_int(target - right);
    }
    want = clamp_axis(want, view, world);
    if (smooth <= 0 || smooth >= GW_FX_ONE) {
        return want;
    }
    return cur + gw_fx_mul(want - cur, smooth);
}

void gw_camera_follow(gw_camera *c, int32_t tx, int32_t ty)
{
    c->x = follow_axis(c->x, tx, c->view_w, c->dead_w, c->world_w, c->smooth);
    c->y = follow_axis(c->y, ty, c->view_h, c->dead_h, c->world_h, c->smooth);
}

void gw_camera_apply(const gw_camera *c, int32_t dx, int32_t dy)
{
    gw_set_origin(-gw_fx_floor(c->x) + dx, -gw_fx_floor(c->y) + dy);
}

void gw_parallax(const gw_camera *c, gw_fixed factor_x, gw_fixed factor_y, int32_t *scroll_x, int32_t *scroll_y)
{
    if (scroll_x != NULL) {
        *scroll_x = gw_fx_floor(gw_fx_mul(c->x, factor_x));
    }
    if (scroll_y != NULL) {
        *scroll_y = gw_fx_floor(gw_fx_mul(c->y, factor_y));
    }
}
