# 兼容 G&W

游戏从高清的现代风格做起（见 `AGENTS.md` 的“高清和原生”），不要为了 G&W 降低现代掌机上的表现。玩法简单、画面不靠高清也成立、内存放得下的游戏，做完后向用户建议另做 G&W 版。现代档的游戏可以同时支持改装的 G&W：在 game.json 的 `targets` 里加上 `armv7em-dp`。G&W 上按经典档运行：宽 320（`gw_width()`）、效果等级 1、RGB565，`gw pack` 另打一个 G&W 版的包 `build/<名字>@gnw-zelda.gwp`（G&W 的代码和素材），通用的包不带它们。条件：

- 代码、数据和堆也放得进 G&W 的 {{GNW_GAME_RAM_KB}}KB 游戏区。现代掌机要的堆大时，给 G&W 版另写一个小的：`"memory": {"heap": "8M", "stack": "16K", "gnw_heap": "400K"}`，`gw` 在 G&W 上按它检查、运行和打包。大块的效果画布只在 `gw_effects() >= GW_EFFECTS_ENHANCED` 时分配，只用一次的大图用完就 close。
- `buttons` 只写 G&W 有的键。X、Y、L1、R1 只做附加的快捷键：用 `gw->sys->buttons_available()` 查到有才用，没有它们也要能玩。
- 每帧的绘制量不超过 G&W 的预算 {{GNW_DRAW_BUDGET}}。{{GNW_DRAW_COSTS}}。

装到 G&W 上：请玩家把 G&W 的卡插到电脑上，用 `gw cards` 认出来、问过玩家，再 `gw preview --card <编号>`，拷的就是 G&W 版（见 `guide/handheld.md`）。

`gw validate` 按两台设备的预算检查。`gw test` 把每个脚本在 G&W 上再运行一遍，导出的状态必须相同，绘制量不能超预算；按了 X、Y、L1、R1 的脚本不在 G&W 上重跑，所以每条规则至少要有一个只用 G&W 的键的脚本覆盖。`gw run --platform gnw-zelda` 看 G&W 上的画面；G&W 上画法不同时（比如硬边的光照），另写一个以 `platform gnw-zelda` 开头的脚本给它做 `snapshot`。
