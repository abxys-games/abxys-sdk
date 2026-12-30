# Assets (assets/)

| File | Content |
|---|---|
| `*.txt` | Text pixel art, see the examples below. `font` blocks are fonts; `sprite` lines and `meta` lines can carry metadata. `.` is transparent; characters of the default palette: `k` black, `d` dark gray, `l` light gray, `w` white, `r` red, `o` orange, `y` yellow, `g` green, `e` dark green, `c` cyan, `b` blue, `n` navy, `p` purple, `m` pink, `t` brown. `map` blocks are tile maps (levels) |
| `NAME.png`, `NAME@WxH.png` | Images, shown in their original colors (at most 255 colors, reduced automatically if there are more; translucent pixels become either transparent or opaque). `@16x16` cuts the image into frames of 16×16. They have their own palette, so `gw_use_palette` doesn't recolor them; use text pixel art for images that change color |
| `NAME@2x.png`, `NAME@3x.png` | HD images (modern profile): PNGs drawn at a density of 2 or 3, true color with smooth alpha. The logical size is the number of pixels divided by the density; `@16x16@2x` cuts frames (16×16 is the logical size). Draw them with `gw_image` and `gw_image_ex` as usual, and the system picks the sharpest one for the screen. On the G&W they are ordinary images reduced to 1x |
| `NAME@native.png`, `NAME@native.sdkfont`, `NAME@native@24.ttf` | Images and smooth fonts for native mode (modern profile, see `guide/screens.md`): drawn and sized for the native canvas of 480 lines and shared by all three ratios. Images can also have a `NAME@native@2x.png`; `@16x16@native.png` cuts frames |
| `NAME.sfx.json` | Sound effects, times in seconds. One layer: `{"wave": "sine", "freq": 660, "freq_end": 1320, "attack": 0.005, "sustain": 0.03, "decay": 0.08, "volume": 0.6}`; wave is square (with `duty`), triangle, saw, sine or noise. Optional: `slide: "fast"` (the pitch slides fast at first, then slowly; for hits and falling), `decay_curve: "smooth"` (the tail fades fast at first, then slowly; for knocks and bells), `detune` (in cents, adds a slightly higher tone for a fuller sound), `filter: {"type": "lowpass" / "highpass" / "bandpass", "cutoff": 2000, "cutoff_end": 400, "q": 0.7}` (a sweeping filter: noise through a lowpass is a thud, through a bandpass a whoosh), `vibrato_depth` (how far the pitch swings, 0 to 0.5 of the frequency; 0.06 is about a semitone) and `vibrato_hz` (swings per second, 0 to 50). `duty` is 0.05 to 0.95, `volume` 0 to 1, frequencies 20 to 10000. Several layers: `{"layers": [layer, layer, ...], "echo": {"delay": 0.12, "feedback": 0.3, "mix": 0.3}, "volume": 0.8}`; each layer can have a `start` (in seconds, for arpeggios and repeated notes). Good effects mostly stack a few layers of sine, triangle and filtered noise: landing is a low sine sliding down plus a little lowpass noise; clearing is a chord of sines with a smooth tail and echo. A single square wave only suits a retro style |
| `NAME.mml` | Music: `t120` sets the tempo; lines that start with `A` to `H` are voices; `c d e f g a b` (`+` sharp, `-` flat, a length, `.` dotted), `r` rest, `o4` / `<` / `>` octave, `l8` default length, `v12` volume, `@0` to `@5` waveform (square 50%, square 25%, triangle, saw, noise, sine), `k30` decay (every note fades within 0.3 seconds, like plucked strings and piano; without it a note sounds until released), `[ ... ]2` repeat, `L` loop point (looping music returns here at the end; what comes before is an intro played once) |
| `NAME.sdkfont` | A font that comes with the SDK; the file holds its name: `fusion-pixel-12` (pixel font with Chinese, 12 high) or `noto-sans-sc 16` (smooth sans serif for Chinese and Latin, 16 is the size). Only the characters in use are packed |
| `NAME@16.ttf` | Your own TrueType font (you need a license; only glyf outlines, no .otf), compiled to smooth text at size 16; only the characters in use are packed. Use it for titles that need weight and character: pick a font under the OFL from Google Fonts (for Chinese, for example ZCOOL KuaiLe or the Black weight of Noto Sans SC), add the static .ttf, and keep the license file in the project |
| `NAME.bdf` | Bitmap font (Chinese and others; you need a license); only the characters in use are packed. `NAME.chars` lists more characters to keep (also works for `.sdkfont`) |
| `NAME.wav` | Sound effect (`NAME.music.wav` is music) |
| Other files | Packed as they are; read them with `gw->assets->read` |

Example of a font: `chars=` lists the characters of the glyphs (no spaces; UTF-8 characters such as Chinese are allowed), and the glyphs follow in that order. `.` is empty and any other character is ink; the color comes from `gw_text_font`. Characters that the font doesn't have (including the space) take up room but draw nothing. With `proportional`, the width of each character follows its rightmost ink (`spacing=2` changes the spacing), which looks better for Latin text.

```
font big 5x7 chars=0123456789:
.###.
#...#
...
```

Metadata goes on the `sprite` line, or on a `meta NAME ...` line for images defined elsewhere (PNGs, for example). It becomes constants in `assets.h`, so the code doesn't repeat the numbers:

```
sprite hero 16x16 frames=4 origin=8,15 box=3,2,10,14 anim=idle:0 anim=walk:1-3@8
meta boss origin=32,60 anim=roar:0-5@6
```

| Syntax | Meaning | Constants |
|---|---|---|
| `origin=X,Y` | position of the origin (feet, center) within a frame | `ASSET_HERO_ORIGIN_X`, `_ORIGIN_Y` |
| `box=X,Y,W,H` | position and size of the collision box within a frame | `ASSET_HERO_BOX_X`, `_BOX_Y`, `_BOX_W`, `_BOX_H` |
| `anim=NAME:FIRST-LAST@TICKS` | an animation: frame numbers start at 0, each is shown for TICKS game frames (1 if omitted) | `ASSET_HERO_WALK_FIRST`, `_WALK_COUNT`, `_WALK_TICKS` |

Playing an animation: `frame = ASSET_HERO_WALK_FIRST + (t / ASSET_HERO_WALK_TICKS) % ASSET_HERO_WALK_COUNT`, where `t` is the number of frames since it started.

Levels are drawn in `map` blocks: first say what each character is, then draw row by row. `.` is an empty cell; `tile # 1` makes `#` draw frame 1 of the tile image (`flipx` and `flipy` can follow); `object P` makes `P` an object (start, coin, enemy): its cell is empty, and `gw_map_objects(ASSET_LEVEL, things, ASSET_LEVEL_OBJECTS)` reads the positions (each has the character `kind`, `col` and `row`). `assets.h` has `ASSET_LEVEL_W`, `_H` and `_OBJECTS`. A complete example is `assets/level.txt` in the Platformer template.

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

Example of text pixel art (further frames follow below; a `palette` block can define your own colors, which the game turns on with `gw_use_palette(ASSET_NAME)`):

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

## Images that react to light (modern profile)

An HD image with a normal map is lit while the game runs: lamps, explosions and muzzle flashes shade it from the side they are on, so no lit copies of the picture are needed.

- **Files**: `tank@2x.png` and `tank_n@2x.png` with the same size and the same frames. The normal map says for every pixel where the surface faces: red = 128 + 127·x (right), green = 128 + 127·y (down), blue = 128 + 127·z (towards the player), with (x, y, z) of length 1, so `#8080FF` is flat. Its alpha is the shine: 128 matte (stone, cloth), 160 to 200 painted metal, 255 polished; 0 is not lit (glowing lamps, windows).
- **Making one**: render it from the same 3D model as the picture, or make a gray height map and take the slopes: x = (height left − height right)·k, y = (height above − height below)·k, z = 1, then divide by the length. Look at it lit from the left, the right and above before you go on; if bumps look like dents, a sign is wrong.
- **The picture itself** is what it looks like without lamps: paint it with soft light from everywhere and without hard highlights or shadows, because every light only adds to it. For a dark scene draw it dark or multiply the scene first, and let the lamps bring the color back.

```c
gw_light lights[2] = {
    /* a lamp: position on the picture, height above it, reach, color, strength (256 = the color as it is) */
    {.x = GW_FX(lamp_x), .y = GW_FX(lamp_y), .z = GW_FX(24), .radius = GW_FX(90), .color = GW_RGB(255, 180, 100), .strength = 220},
    /* radius 0: a direction, the same everywhere; it points from the picture to the light (here from the upper left) */
    {.x = GW_FX(-1), .y = GW_FX(-1), .z = GW_FX(1), .color = GW_RGB(120, 150, 255), .strength = 90},
};
gw_image_lit(ASSET_GROUND, ASSET_GROUND_N, 0, 0, 0, 0, lights, 2);                             /* ground: every pixel by itself */
gw_image_lit(ASSET_TANK, ASSET_TANK_N, frame, x, y, GW_DRAW_LIT_WHOLE, lights, 2); /* characters and objects: cheaper, and with highlights */
```

- At most 8 lights for each drawing; pass only the ones that matter there. A lamp costs only where it reaches, so many small ones are fine and a few that cover the whole screen are not: on the RG34XX, 2 lamps over the whole screen take half of a frame's time.
- Rotated and scaled lit images cost much more than upright ones: draw the angles in advance as frames, each with its normals.
- The normal map of an HD canvas is another HD canvas (`gw_canvas_hd`), passed as `normal` of `gw_draw_canvas_ex`; it has no alpha and is matte.
- Lights only change the picture. On the G&W and on systems that are older than this, the image is drawn without them, so nothing the player has to see may depend on a light.
