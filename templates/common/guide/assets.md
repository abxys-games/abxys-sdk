# 素材（assets/）

| 文件 | 内容 |
|---|---|
| `*.txt` | 文本像素图，见下面的例子；`font` 块是字体；`sprite` 行和 `meta` 行可以写元数据。`.` 透明；默认调色板的字符：`k` 黑 `d` 深灰 `l` 浅灰 `w` 白 `r` 红 `o` 橙 `y` 黄 `g` 绿 `e` 深绿 `c` 青 `b` 蓝 `n` 深蓝 `p` 紫 `m` 粉 `t` 棕；`map` 块是瓦片地图（关卡） |
| `NAME.png`、`NAME@WxH.png` | 图像，按原图的颜色显示（最多 255 种颜色，超出时自动减色；半透明的像素按透明或不透明处理）；`@16x16` 表示切成 16×16 的多帧。它自带调色板，`gw_use_palette` 换色对它不起作用，要换色的图用文本像素图 |
| `NAME@2x.png`、`NAME@3x.png` | 高清图像（现代档）：按 2 倍、3 倍密度画的 PNG，真彩色、alpha 平滑，逻辑大小是像素数除以密度，`@16x16@2x` 切多帧（16×16 是逻辑大小）。`gw_image`、`gw_image_ex` 照常画，系统按画面挑清晰的那一份；G&W 上是缩成 1 倍的普通图 |
| `NAME@native.png`、`NAME@native.sdkfont`、`NAME@native@24.ttf` | 原生模式的图像和平滑字（现代档，见 `AGENTS.md` 的“高清和原生”）：按 480 行的原生画布画、定字号，三档比例共用；图像可以另给 `NAME@native@2x.png`，`@16x16@native.png` 切多帧 |
| `NAME.sfx.json` | 音效，时间单位是秒。一层：`{"wave": "sine", "freq": 660, "freq_end": 1320, "attack": 0.005, "sustain": 0.03, "decay": 0.08, "volume": 0.6}`，wave 可以是 square（加 `duty`）、triangle、saw、sine、noise。可选：`slide: "fast"`（滑音先快后慢，撞击、落下用）、`decay_curve: "smooth"`（余音先快后慢，敲击、铃声用）、`detune`（音分，叠一个略高的音，声音更厚）、`filter: {"type": "lowpass" / "highpass" / "bandpass", "cutoff": 2000, "cutoff_end": 400, "q": 0.7}`（扫频的滤波器，噪声过低通是闷响、过带通是“嗖”）、`vibrato_depth`（音高上下摆的幅度，0–0.5 倍频率，0.06 约半个音）和 `vibrato_hz`（每秒摆几次，0–50）。`duty` 是 0.05–0.95，`volume` 0–1，频率 20–10000。多层叠加：`{"layers": [层, 层, ...], "echo": {"delay": 0.12, "feedback": 0.3, "mix": 0.3}, "volume": 0.8}`，每层可以加 `start`（从第几秒开始，做琶音和连响）。好听的音效多用 sine、triangle 和滤过的 noise 叠几层：落地是低频正弦往下滑加一点低通噪声，消除是几层正弦的和弦加 smooth 余音和回声；单层方波只适合复古风格 |
| `NAME.mml` | 音乐：`t120` 设速度；`A`–`H` 开头的行是声部；`c d e f g a b`（`+` 升、`-` 降、长度、`.` 附点）、`r` 休止、`o4` / `<` / `>` 八度、`l8` 默认长度、`v12` 音量、`@0`–`@5` 波形（方波 50%、方波 25%、三角、锯齿、噪声、正弦）、`k30` 衰减（每个音在 0.3 秒内淡下去，像拨弦和钢琴；不写是一直响到松开）、`[ ... ]2` 重复、`L` 循环点（循环播放时播完回到这里，前面的是只播一次的前奏） |
| `NAME.sdkfont` | SDK 自带的字体，内容写字体的名字：`fusion-pixel-12`（中文像素字，字高 12）；或者 `noto-sans-sc 16`（平滑的中英文无衬线体，16 是字号）。只打包用到的字 |
| `NAME@16.ttf` | 自带的 TrueType 字体（要有授权，只支持 glyf 轮廓，不支持 .otf），按字号 16 编成平滑字，只打包用到的字。标题要粗、要有个性时用它：从 Google Fonts 挑一款 OFL 许可的（中文例如 ZCOOL KuaiLe、Noto Sans SC 的 Black），静态的 .ttf 放进来，许可证文件一起放在项目里 |
| `NAME.bdf` | 点阵字体（中文等），只打包用到的字；`NAME.chars` 列出另外要留的字（对 `.sdkfont` 也一样） |
| `NAME.wav` | 音效（`NAME.music.wav` 是音乐） |
| 其他文件 | 原样打包，用 `gw->assets->read` 读取 |

字体的例子：`chars=` 列出字形对应的字符（不能有空格，可以有中文等 UTF-8 字符），字形按这个顺序往下写；`.` 是空白，其他字符都是笔画，颜色由 `gw_text_font` 指定。字体里没有的字符（包括空格）只占位不画。写了 `proportional` 时每个字的宽度按它最右边的笔画算（`spacing=2` 改字距），西文更好看。

```
font big 5x7 chars=0123456789:
.###.
#...#
...
```

元数据写在 `sprite` 行上，或者用 `meta 名字 ...` 行写给别处定义的图像（例如 PNG）；它们变成 `assets.h` 里的常量，代码里不用再写一遍数字：

```
sprite hero 16x16 frames=4 origin=8,15 box=3,2,10,14 anim=idle:0 anim=walk:1-3@8
meta boss origin=32,60 anim=roar:0-5@6
```

| 写法 | 含义 | 生成的常量 |
|---|---|---|
| `origin=X,Y` | 原点（脚底、中心）在一帧里的位置 | `ASSET_HERO_ORIGIN_X`、`_ORIGIN_Y` |
| `box=X,Y,W,H` | 碰撞框在一帧里的位置和大小 | `ASSET_HERO_BOX_X`、`_BOX_Y`、`_BOX_W`、`_BOX_H` |
| `anim=NAME:FIRST-LAST@TICKS` | 一段动画：帧号从 0 起，每帧显示 TICKS 个游戏帧（不写是 1） | `ASSET_HERO_WALK_FIRST`、`_WALK_COUNT`、`_WALK_TICKS` |

播放动画：`frame = ASSET_HERO_WALK_FIRST + (t / ASSET_HERO_WALK_TICKS) % ASSET_HERO_WALK_COUNT`，`t` 是这段动画开始后的帧数。

关卡用 `map` 块画：先说明每个字符，再一行一行地画。`.` 是空格子；`tile # 1` 表示 `#` 画瓦片图的第 1 帧（可以加 `flipx`、`flipy`）；`object P` 表示 `P` 是物体（起点、金币、敌人），格子是空的，位置由 `gw_map_objects(ASSET_LEVEL, things, ASSET_LEVEL_OBJECTS)` 读出来（每个有 `kind` 字符、`col`、`row`）。`assets.h` 里有 `ASSET_LEVEL_W`、`_H`、`_OBJECTS`。完整的例子见 Platformer 模板的 `assets/level.txt`。

```
map level 20x14 tiles=tiles
tile # 1
tile B 2
object P
object o
....................
.P.o......BB........
####################
```

文本像素图的例子（多帧往下接着写；`palette` 块可以定义自己的颜色，游戏用 `gw_use_palette(ASSET_名字)` 启用）：

```
sprite coin 8x8 frames=2
..yyyy..
.yyyyyy.
yyywwyyy
yyywwyyy
yyyyyyyy
yyyyyyyy
.yyyyyy.
..yyyy..
...yy...
..yyyy..
..ywwy..
..ywwy..
..yyyy..
..yyyy..
..yyyy..
...yy...
```
