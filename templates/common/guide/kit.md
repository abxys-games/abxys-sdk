# 工具库和函数表

通用的逻辑不要自己重写：先在这里找。

`<gw/gw.h>` 已经包含它们。源码编进游戏，没用到的不占游戏包。完整的说明在各头文件的注释里：编译过一次后，`build/sdk-include/gw/` 就是这个 `gw` 自带的 SDK 头文件（`gw.h`、`gw_api.h`、`kit/*.h`），拿不准某个函数的规则时直接读它。

| 要做的事 | 写法 |
|---|---|
| 菜单光标按住连发 | `if (gw_repeat(20, 6) & GW_BUTTON_DOWN) cursor++;`（刚按下算一次，按住 20 帧后每 6 帧一次） |
| 按键按住了多久 | `gw_held_frames(GW_BUTTON_A)`：刚按下是 1，没按是 0（蓄力、长按确认） |
| 落地前提前按的跳跃 | `if (on_ground && gw_buffered(GW_BUTTON_A, 6)) jump();`（6 帧内按过就算，取走后不再算） |
| 方向 | `gw_axis_x()`、`gw_axis_y()`：-1、0、1 |
| 两个矩形碰没碰到 | `gw_overlap(ax, ay, aw, ah, bx, by, bw, bh)`；圆用 `gw_circles_overlap`，点用 `gw_point_in` |
| 角色在瓦片地图里走、跳、被墙挡住 | 位置和速度用 `gw_fixed`（16.16 定点数，`GW_FX(1.5)`、`gw_fx_from_int`、`gw_fx_floor`）。先写一个 `gw_tilemap`（地图数组、列数行数、瓦片大小、地图位置、哪些瓦片实心、地图外面哪几边是墙；地图素材读出的 16 位格子放在最后一个字段 `cells`），然后每帧 `hit = gw_move_box(&map, &x, &y, w, h, dx, dy)`：先横后竖，贴着墙停下，返回 `GW_HIT_LEFT / RIGHT / UP / DOWN`（落地是 `GW_HIT_DOWN`）。`gw_box_on_ground(&map, x, y, w, h)` 判断能不能起跳，`gw_box_hits` 判断一个像素盒子有没有碰到墙。完整的例子见 Platformer 模板（`gw new x --template platformer`） |
| 播放素材里写的动画 | `gw_image(ASSET_HERO, gw_anim_frame(GW_ANIM(ASSET_HERO, WALK), t, 1), x, y, 0)`，`t` 是这段动画开始后的帧数，最后一个参数是要不要循环。要自己记着播到哪：`gw_anim a;`，`gw_anim_play(&a, GW_ANIM(ASSET_HERO, WALK), 1)`（每帧调也不会重来）、`gw_anim_step(&a)`、`gw_anim_now(&a)`、`gw_anim_done(&a)` |
| 数值平滑地变化 | `x = gw_tween(-100, 20, t, 12, GW_EASE_OUT_BACK)`：12 帧内从 -100 到 20，`t` 是第几帧。曲线：`GW_EASE_LINEAR`、`_IN`、`_OUT`（界面滑入）、`_IN_OUT`、`_OUT_CUBIC`、`_OUT_BACK`（冲过头再回来）、`_OUT_BOUNCE`（落地弹几下）、`_OUT_ELASTIC`（弹簧）。`gw_approach(v, target, step)` 每帧向目标靠近一步；`gw_lerp`、`gw_clamp`、`gw_min`、`gw_max`、`gw_abs`、`gw_sign` |
| 文字居中、右对齐 | `gw_text_aligned(font, 160, y, GW_ALIGN_CENTER, "GAME OVER", c)`（font 为 0 是系统字体；`GW_ALIGN_RIGHT` 时 x 是右端）；带格式用 `gw_textf_aligned`；`gw_text_shadow` 多画一层阴影 |
| 一段话自动换行 | `gw_text_box(font, x, y, w, GW_ALIGN_LEFT, "long text ...", c)` 返回写了多高；`gw_text_box_height(font, w, text)` 先算高度好画底框；中文自动守避头尾（标点不放在行首），行距是字体的行高 |
| 分数、时间 | `gw_format_int(buf, score, 6, '0')` 得到 `"000042"`；`gw_format_time(buf, frames, 60, 1)` 得到 `"1:15.50"`。不经过 printf，游戏包更小 |
| 面板、进度条 | `gw_panel(x, y, w, h, fill, border)`（先 `gw_blend_alpha(160)` 就是半透明的）；`gw_bar(x, y, w, h, hp, max_hp, GW_GREEN, GW_DARK_GRAY)` |
| 菜单 | `static const char *const items[] = {"RESUME", "QUIT"}; static gw_menu menu = {.items = items, .count = 2, .x = 160, .y = 100, .align = GW_ALIGN_CENTER};`，`game_update` 里 `int32_t pick = gw_menu_update(&menu);`（选中返回序号，B 返回 `GW_MENU_CANCEL`，否则 `GW_MENU_NONE`；`menu.moved` 表示光标动了），`game_render` 里 `gw_menu_draw(&menu)` |
| 粒子 | `static gw_particle store[128]; static gw_particles fx;`，`game_init` 里 `gw_particles_init(&fx, store, 128, 1)`；要冒火花时 `gw_particles_emit(&fx, &gw_fx_sparks, x, y)`（预设还有 `gw_fx_explosion`、`gw_fx_dust`、`gw_fx_smoke`、`gw_fx_confetti`，也可以复制一份改参数，例如把 `glow` 写成 0 就不发光）；每帧 `gw_particles_step(&fx)`、`gw_particles_draw(&fx)` |
| 震屏、闪屏 | `gw_shake_start(&shake, 4, 12, seed)`，每帧 `gw_shake_step(&shake)`，画世界时把 `gw_shake_x(&shake)`、`gw_shake_y(&shake)` 加到原点上；`gw_flash_start(&flash, GW_WHITE, 160, 8)`，每帧 `gw_flash_step`，最后 `gw_flash_draw(&flash)` |
| 飘字 | `static gw_popups pops;`，`gw_popup_add(&pops, x, y, "+100", GW_YELLOW)`，每帧 `gw_popups_step(&pops)`、`gw_popups_draw(&pops, font)` |
| 对话框逐字显示 | `gw_typewriter_start(&tw, "你好……", 3)`（每 3 帧一个字）；每帧 `if (gw_typewriter_step(&tw)) 播打字音`；按 A 时 `gw_typewriter_skip(&tw)`；`gw_typewriter_draw(&tw, font, x, y, w, color)` 自动换行 |
| 镜头 | `gw_camera_init(&cam, gw_width(), gw_height(), world_w, world_h)`；每帧 `gw_camera_follow(&cam, hero_x, hero_y)`；画世界前 `gw_camera_apply(&cam, shake_x, shake_y)`，画界面前 `gw_set_origin(0, 0)`。视差：`gw_parallax(&cam, GW_FX(0.5), 0, &sx, &sy)` 算出远景层的卷动量，交给 `gw_tile_layer` |
| 光照 | `gw_light_begin(mask, GW_RGB(40, 40, 70))`、`gw_light_add(mask, x, y, 60, color)`（屏幕坐标，最多 16 盏）、`gw_light_apply(mask)`。`mask` 是一块和画面一样大的画布（`gw_canvas`，经典档占 150KB 堆，现代档最多 400KB），G&W 上传 0 就行：那里改用硬边的做法、不用遮罩，`mask = gw_effects() >= GW_EFFECTS_ENHANCED ? gw_canvas(gw_width(), gw_height()) : 0;` |
| 平台跳跃、俯视移动 | 手感调好的控制器：`gw_platformer_init(&p, x, y, w, h)`，每帧 `uint32_t ev = gw_platformer_step(&p, &map, gw_held())`，`ev & GW_MOVE_JUMPED / LANDED / BUMPED / WALLED` 播音效、放粒子；带土狼时间、跳跃缓冲、按得短跳得低。俯视：`gw_topdown_init`、`gw_topdown_step`，八方向、斜着走不更快。参数都在结构体里，可以改 |
| 场景 | 每个界面写成 `gw_scene`（`enter`、`update`、`render` 三个函数）；`gw_scenes_start(&scenes, &title)`，`game_update` 里 `gw_scenes_update(&scenes)`，`game_render` 里 `gw_scenes_render(&scenes)`；换场景 `gw_scenes_go(&scenes, &play, GW_TRANS_FADE, 12)`（`GW_TRANS_WIPE` 从左盖到右，`GW_TRANS_IRIS` 收成一个圆再打开）。原生画面已经画得很满时用后两种：淡入淡出要多盖一整屏半透明，约占绘制预算的三分之一，后两种盖住的地方不画。转场期间场景不更新 |
| 存档升级 | 存档结构体的第一个字段写 `gw_save_tag tag;`，`gw_save_write(0, &s, sizeof(s), 2)` 存（2 是存档版本），`gw_save_read(0, &s, sizeof(s), 2, upgrade)` 读：返回 `GW_SAVE_LOADED`、`GW_SAVE_UPGRADED`（旧版本，已经交给你的 `upgrade` 函数改成新的）、`GW_SAVE_NONE`（没有存档）或 `GW_SAVE_BAD` |

特效只管画，不改游戏状态，也不用 `gw_random`；效果等级高的设备上会自动加量（粒子翻倍并发光、光照软边、飘字淡出）。

单元测试里没有帧循环，按键状态要自己喂：`gw_input_reset(); gw_input_feed(GW_BUTTON_A);` 每调一次是一帧。

## 函数表

`AGENTS.md` 和上表的写法都是 `gw.h` 里的简写，背后是函数表 `gw`（`const gw_api *`）。简写没有覆盖的功能直接调函数表：

| 函数表 | 函数 |
|---|---|
| `gw->gfx` | `set_palette(colors, first, count)` 改调色板的一段（`gw_color`，0 号色透明）；`set_blend(mode, alpha)`、`draw_image_ex` 等上表各项背后的函数，精确的规则写在 `gw_api.h` 的注释里 |
| `gw->audio` | `set_volume(v)` 设游戏的总音量（0–255，音效和音乐都乘上它，再乘上玩家在系统里调的音量）；`play_sfx_ex`、`play_music_ex` 等上表各项背后的函数 |
| `gw->assets` | `open(name)` 按名字找，找不到返回 0（名字是运行时才拼出来的时候用）；`preload(h)`；`length(h)` 资源的字节数；`read(h, offset, buf, len)` 读原始数据（`assets/` 里不认识的文件原样打包，用它读）；`close(h)` |
| `gw->time` | `frame()`（简写 `gw_frame()`）从 INIT 开始的帧数；`seed()` 本次运行的种子 |
| `gw->mem` | `alloc(bytes)`、`free(p)`、`heap_free()` 剩余的堆 |
| `gw->sys` | `request_exit()` 结束游戏回到菜单；`screen_width()`、`screen_height()`；`buttons_available()` 本平台有哪些逻辑按键；`info(key)` 按编号查询设备的一项能力（简写 `gw_info(key)`，`gw_effects()` 就是 `GW_INFO_EFFECTS`），不认识的编号返回 0 |
| `gw->debug` | `cycles()` 设备上的 CPU 周期数（桌面上是 0，测性能用）；`export_state(key, data, len)` 导出一段二进制状态，`gw_export_int` 是它的简写 |
