package assets

import (
	"fmt"
	"regexp"
	"strconv"
	"strings"
	"unicode/utf8"
)

// 文本像素图（assets/*.txt）。示例：
//
//	// 注释以 // 开头
//	palette sea
//	~ #1040A0
//	* #FFFFFF
//
//	sprite hero 8x8 frames=2
//	..kkkk..
//	...
//	sprite wave 4x2 palette=sea
//	~*~*
//	*~*~
//
//	font digits 5x7 chars=0123456789:
//	.###.
//	...
//
// sprite 行上还可以写元数据，gw 把它们写进生成的资源头文件（build/gen/assets.h，见 header.go）：
//
//	sprite hero 16x16 frames=4 origin=8,15 box=3,2,10,14 anim=idle:0 anim=walk:1-3@8
//	meta boss origin=32,60 anim=roar:0-5@6        // 给别处定义的图像（例如 boss@64x64.png）加元数据
//
// origin=X,Y 是原点（脚底、中心）在一帧里的位置；box=X,Y,W,H 是碰撞框；anim=NAME:FIRST-LAST@TICKS 是一段动画，
// 帧号从 0 起，@TICKS 是每帧显示几个游戏帧（不写是 1）。
//
// map 是瓦片地图（编成 GWMP，游戏用 SDK 工具库的 gw_map_load 读）。先用 tile 和 object 行说明每个字符，再一行一行地画：
//
//	map level 20x14 tiles=tiles     // tiles= 可选：瓦片图的名字，用来检查帧号、画总览图
//	tile # 1                        // # 是瓦片图的第 1 帧（格子的值 1）
//	tile < 3 flipx                  // 也可以带 flipx、flipy
//	object P                        // P 是物体：格子是空的，位置记进物体表（起点、金币、敌人）
//	....................
//	.P..##....<.........
//
// '.' 永远是空格子；地图里的字符都要有定义，每行不能有空格。资源头文件里有 ASSET_LEVEL_W、_H 和 _OBJECTS。
//
// sprite 的各帧依次往下写（空行会被忽略）。'.' 永远是透明；默认调色板用 k d l w r o y g e c b n p m t
// 表示 15 种有名字的颜色；自定义调色板的字符按定义顺序对应索引 1、2、3……，并生成同名的调色板资源，
// 游戏用 gw_use_palette 启用它。
//
// font 是等宽字体，游戏用 gw_text_font 写字：chars= 列出字形对应的字符（ASCII 33–126，不能有空格），
// 字形按这个顺序往下写，每个 WxH；'.' 是空白，其他任何字符都是笔画（画出来的颜色由 gw_text_font 指定）。
// 编出的图像从 chars 里最小的字符排到最大的，中间没写的字符是空白帧。

type textBlock struct {
	file    string
	line    int
	kind    string // "palette"、"sprite"、"font"、"meta" 或 "map"
	name    string
	args    map[string]string
	meta    ImageInfo       // origin=、box=、anim=（sprite 和 meta）
	legend  map[byte]mapDef // map 块的 tile 和 object 行
	w, h    int
	rows    []textRow
	palette []paletteEntry
}

// mapDef 是地图里一个字符的含义：瓦片（格子的值，含翻转位）或物体。
type mapDef struct {
	cell   uint16
	object bool
	line   int
}

type textRow struct {
	line int
	text string
}

type paletteEntry struct {
	char  byte
	color uint32 // 0x00RRGGBB
}

// Error 是带位置的素材错误。
type Error struct {
	File string
	Line int
	Msg  string
}

func (e *Error) Error() string {
	if e.Line > 0 {
		return fmt.Sprintf("%s:%d: %s", e.File, e.Line, e.Msg)
	}
	return fmt.Sprintf("%s: %s", e.File, e.Msg)
}

func parseText(file string, data []byte) ([]*textBlock, error) {
	var blocks []*textBlock
	var cur *textBlock
	for i, raw := range strings.Split(string(data), "\n") {
		line := strings.TrimRight(raw, " \t\r")
		ln := i + 1
		if line == "" || strings.HasPrefix(strings.TrimSpace(line), "//") {
			continue
		}
		f := strings.Fields(line)
		switch f[0] {
		case "palette", "sprite", "font", "meta", "map":
			b := &textBlock{file: file, line: ln, kind: f[0], args: map[string]string{}}
			if len(f) < 2 {
				return nil, &Error{file, ln, f[0] + " needs a name"}
			}
			b.name = f[1]
			rest := f[2:]
			if b.kind == "sprite" || b.kind == "font" || b.kind == "map" {
				if len(rest) == 0 {
					return nil, &Error{file, ln, b.kind + " needs a size like 16x16"}
				}
				ws, hs, ok := strings.Cut(rest[0], "x")
				var e1, e2 error
				b.w, e1 = strconv.Atoi(ws)
				b.h, e2 = strconv.Atoi(hs)
				if !ok || e1 != nil || e2 != nil || b.w < 1 || b.h < 1 || b.w > 1024 || b.h > 1024 || (b.kind == "map" && b.w*b.h > 65535) {
					return nil, &Error{file, ln, fmt.Sprintf("bad size %q, want WxH like 16x16", rest[0])}
				}
				rest = rest[1:]
			}
			for _, kv := range rest {
				k, v, ok := strings.Cut(kv, "=")
				switch {
				case (b.kind == "sprite" || b.kind == "meta") && ok && (k == "origin" || k == "box" || k == "anim"):
					if err := parseMeta(&b.meta, k, v); err != nil {
						return nil, &Error{file, ln, fmt.Sprintf("bad %s: %v", kv, err)}
					}
					continue
				case b.kind == "map" && ok && k == "tiles":
				case b.kind == "map":
					return nil, &Error{file, ln, fmt.Sprintf("unknown option %q (map takes tiles=NAME)", kv)}
				case b.kind == "meta":
					return nil, &Error{file, ln, fmt.Sprintf("unknown option %q (meta takes origin=X,Y box=X,Y,W,H anim=NAME:FIRST-LAST@TICKS)", kv)}
				case b.kind == "sprite" && ok && (k == "frames" || k == "palette"):
				case b.kind == "font" && ok && (k == "chars" || k == "spacing"):
				case b.kind == "font" && !ok && kv == "proportional":
				case b.kind == "font":
					return nil, &Error{file, ln, fmt.Sprintf("unknown option %q (font takes chars=CHARACTERS, proportional and spacing=N)", kv)}
				default:
					return nil, &Error{file, ln, fmt.Sprintf("unknown option %q (sprite takes frames=N palette=NAME origin=X,Y box=X,Y,W,H anim=NAME:FIRST-LAST@TICKS)", kv)}
				}
				b.args[k] = v
			}
			if b.kind == "font" && b.args["chars"] == "" {
				return nil, &Error{file, ln, "font needs chars=CHARACTERS, for example chars=0123456789"}
			}
			blocks = append(blocks, b)
			cur = b
		default:
			if cur != nil && cur.kind == "map" && (f[0] == "tile" || f[0] == "object") {
				if err := parseMapDef(cur, f, file, ln); err != nil {
					return nil, err
				}
				continue
			}
			if cur == nil || cur.kind == "meta" {
				return nil, &Error{file, ln, "expected 'palette NAME', 'sprite NAME WxH', 'font NAME WxH chars=...', 'map NAME WxH' or 'meta NAME ...' before this line"}
			}
			if cur.kind == "palette" {
				if len(f) != 2 || len(f[0]) != 1 || f[0] == "." || !strings.HasPrefix(f[1], "#") || len(f[1]) != 7 {
					return nil, &Error{file, ln, "palette lines look like 'X #RRGGBB' (one character, not '.')"}
				}
				v, err := strconv.ParseUint(f[1][1:], 16, 32)
				if err != nil {
					return nil, &Error{file, ln, fmt.Sprintf("bad color %q", f[1])}
				}
				for _, e := range cur.palette {
					if e.char == f[0][0] {
						return nil, &Error{file, ln, fmt.Sprintf("character %q is already in palette %s", f[0], cur.name)}
					}
				}
				if len(cur.palette) == 255 {
					return nil, &Error{file, ln, "a palette has at most 255 colors"}
				}
				cur.palette = append(cur.palette, paletteEntry{f[0][0], uint32(v) & 0xFFFFFF})
			} else {
				cur.rows = append(cur.rows, textRow{ln, line})
			}
		}
	}
	return blocks, nil
}

// compileText 把所有文本素材里的调色板和精灵编译成资源。调色板可以定义在任何一个文本文件里。
func compileText(blocks []*textBlock) ([]Asset, error) {
	palettes := map[string]*textBlock{}
	var out []Asset
	for _, b := range blocks {
		if b.kind != "palette" {
			continue
		}
		if len(b.palette) == 0 {
			return nil, &Error{b.file, b.line, "palette " + b.name + " has no colors"}
		}
		palettes[b.name] = b
		colors := make([]uint32, len(b.palette))
		for i, e := range b.palette {
			colors[i] = e.color
		}
		data, err := Palette(1, colors)
		if err != nil {
			return nil, &Error{b.file, b.line, err.Error()}
		}
		out = append(out, Asset{Name: b.name, Type: TypePalette, Data: data})
	}
	for _, b := range blocks {
		if b.kind == "map" {
			a, err := compileMap(b)
			if err != nil {
				return nil, err
			}
			out = append(out, a)
			continue
		}
		if b.kind == "font" {
			a, err := compileFont(b)
			if err != nil {
				return nil, err
			}
			out = append(out, a)
			continue
		}
		if b.kind != "sprite" {
			continue
		}
		chars := defaultChars()
		valid := ". k d l w r o y g e c b n p m t"
		if pn, ok := b.args["palette"]; ok && pn != "default" {
			p := palettes[pn]
			if p == nil {
				return nil, &Error{b.file, b.line, fmt.Sprintf("unknown palette %q", pn)}
			}
			chars = map[byte]byte{'.': 0}
			valid = "."
			for i, e := range p.palette {
				chars[e.char] = byte(1 + i)
				valid += " " + string(e.char)
			}
		}
		frames := 1
		if fs, ok := b.args["frames"]; ok {
			n, err := strconv.Atoi(fs)
			if err != nil || n < 1 || n > 1024 {
				return nil, &Error{b.file, b.line, fmt.Sprintf("bad frames=%s", fs)}
			}
			frames = n
		}
		if len(b.rows) != b.h*frames {
			return nil, &Error{b.file, b.line, fmt.Sprintf("sprite %s: %d pixel rows, want %d (%d frames of %d rows)",
				b.name, len(b.rows), b.h*frames, frames, b.h)}
		}
		px := make([]byte, 0, b.w*b.h*frames)
		for _, r := range b.rows {
			if len(r.text) != b.w {
				return nil, &Error{b.file, r.line, fmt.Sprintf("row is %d characters wide, sprite %s is %d", len(r.text), b.name, b.w)}
			}
			for col := 0; col < len(r.text); col++ {
				idx, ok := chars[r.text[col]]
				if !ok {
					return nil, &Error{b.file, r.line, fmt.Sprintf("column %d: character %q is not in the palette (valid: %s)", col+1, r.text[col], valid)}
				}
				px = append(px, idx)
			}
		}
		data, err := Image(b.w, b.h, frames, px)
		if err != nil {
			return nil, &Error{b.file, b.line, err.Error()}
		}
		pal := b.args["palette"]
		if pal == "default" {
			pal = ""
		}
		out = append(out, Asset{Name: b.name, Type: TypeImage, Data: data, Image: &ImageInfo{W: b.w, H: b.h, Frames: frames, Palette: pal}})
	}
	return out, nil
}

// parseMeta 解析 sprite 和 meta 行上的一项元数据。
func parseMeta(m *ImageInfo, key, value string) error {
	ints := func(s string, n int) ([]int, error) {
		parts := strings.Split(s, ",")
		if len(parts) != n {
			return nil, fmt.Errorf("want %d numbers separated by commas", n)
		}
		out := make([]int, n)
		for i, p := range parts {
			v, err := strconv.Atoi(p)
			if err != nil || v < -32768 || v > 32767 {
				return nil, fmt.Errorf("%q is not a number", p)
			}
			out[i] = v
		}
		return out, nil
	}
	switch key {
	case "origin":
		v, err := ints(value, 2)
		if err != nil {
			return err
		}
		if m.Origin != nil {
			return fmt.Errorf("origin is given twice")
		}
		m.Origin = &[2]int{v[0], v[1]}
	case "box":
		v, err := ints(value, 4)
		if err != nil {
			return err
		}
		if m.Box != nil {
			return fmt.Errorf("box is given twice")
		}
		if v[2] < 1 || v[3] < 1 {
			return fmt.Errorf("the box needs a width and height of at least 1")
		}
		m.Box = &[4]int{v[0], v[1], v[2], v[3]}
	case "anim":
		// NAME:FIRST[-LAST][@TICKS]
		name, frames, ok := strings.Cut(value, ":")
		if !ok || !identRE.MatchString(name) {
			return fmt.Errorf("want NAME:FIRST-LAST@TICKS, for example walk:1-3@8 (the name uses letters, digits and _)")
		}
		ticks := 1
		if f, t, ok := strings.Cut(frames, "@"); ok {
			v, err := strconv.Atoi(t)
			if err != nil || v < 1 || v > 10000 {
				return fmt.Errorf("@%s: each frame is shown for 1..10000 game frames", t)
			}
			frames, ticks = f, v
		}
		first, last, ranged := strings.Cut(frames, "-")
		a, err := strconv.Atoi(first)
		z := a
		if err == nil && ranged {
			z, err = strconv.Atoi(last)
		}
		if err != nil || a < 0 || z < a {
			return fmt.Errorf("frames %q: want FIRST or FIRST-LAST, counting from 0", frames)
		}
		for _, x := range m.Anims {
			if x.Name == name {
				return fmt.Errorf("anim %s is given twice", name)
			}
		}
		m.Anims = append(m.Anims, Anim{Name: name, First: a, Count: z - a + 1, Ticks: ticks})
	}
	return nil
}

var identRE = regexp.MustCompile(`^[A-Za-z][A-Za-z0-9_]*$`)

// applyMeta 把 sprite 行和 meta 行上的元数据记到对应的图像上，并检查动画的帧号。meta 可以指向任何来源的图像（包括 PNG）。
func applyMeta(list []Asset, blocks []*textBlock) error {
	byName := map[string]*Asset{}
	for i := range list {
		byName[list[i].Name] = &list[i]
	}
	for _, b := range blocks {
		// 地图的 tiles=NAME：瓦片图要存在，用到的帧号不超过它的帧数。
		if b.kind == "map" && b.args["tiles"] != "" {
			t := byName[b.args["tiles"]]
			if t == nil || t.Image == nil {
				return &Error{b.file, b.line, fmt.Sprintf("map %s: there is no image named %q for tiles=", b.name, b.args["tiles"])}
			}
			for ch, d := range b.legend {
				if !d.object && int(d.cell&0x0FFF) > t.Image.Frames {
					return &Error{b.file, d.line, fmt.Sprintf("tile %c uses frame %d, but %s has %d frames", ch, d.cell&0x0FFF, t.Name, t.Image.Frames)}
				}
			}
		}
		if b.kind != "sprite" && b.kind != "meta" {
			continue
		}
		a := byName[b.name]
		if a == nil || a.Image == nil {
			return &Error{b.file, b.line, fmt.Sprintf("meta %s: there is no image with this name", b.name)}
		}
		if b.meta.Origin != nil {
			if a.Image.Origin != nil {
				return &Error{b.file, b.line, fmt.Sprintf("%s already has an origin", b.name)}
			}
			a.Image.Origin = b.meta.Origin
		}
		if b.meta.Box != nil {
			if a.Image.Box != nil {
				return &Error{b.file, b.line, fmt.Sprintf("%s already has a box", b.name)}
			}
			a.Image.Box = b.meta.Box
		}
		for _, x := range b.meta.Anims {
			if x.First+x.Count > a.Image.Frames {
				return &Error{b.file, b.line, fmt.Sprintf("anim %s uses frames %d-%d, but %s has %d frames (0-%d)",
					x.Name, x.First, x.First+x.Count-1, b.name, a.Image.Frames, a.Image.Frames-1)}
			}
			for _, y := range a.Image.Anims {
				if y.Name == x.Name {
					return &Error{b.file, b.line, fmt.Sprintf("%s already has an anim named %s", b.name, x.Name)}
				}
			}
			a.Image.Anims = append(a.Image.Anims, x)
		}
	}
	return nil
}

// compileFont 把 font 块编成从最小字符排到最大字符的图像，中间缺的字符是空白帧。
func compileFont(b *textBlock) (Asset, error) {
	chars := b.args["chars"]
	// 有非 ASCII 的字符或者 proportional：编成 GWFN（变宽、Unicode）
	runes := []rune(chars)
	_, prop := b.args["proportional"]
	wide := prop
	for _, r := range runes {
		wide = wide || r > 126
	}
	if wide {
		seen := map[rune]bool{}
		for _, r := range runes {
			if r < 33 || r == utf8.RuneError {
				return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: chars cannot contain %q", b.name, r)}
			}
			if seen[r] {
				return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: %q is listed twice in chars", b.name, r)}
			}
			seen[r] = true
		}
		if len(b.rows) != b.h*len(runes) {
			return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: %d pixel rows, want %d (%d glyphs of %d rows)",
				b.name, len(b.rows), b.h*len(runes), len(runes), b.h)}
		}
		return textFontGWFN(b, runes)
	}
	if _, ok := b.args["spacing"]; ok {
		return Asset{}, &Error{b.file, b.line, "spacing= only applies to proportional fonts"}
	}
	lo, hi := byte(126), byte(33)
	seen := map[byte]bool{}
	for i := 0; i < len(chars); i++ {
		c := chars[i]
		if c < 33 || c > 126 {
			return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: chars may only use ASCII 33-126, got byte %d", b.name, c)}
		}
		if seen[c] {
			return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: %q is listed twice in chars", b.name, c)}
		}
		seen[c] = true
		lo, hi = min(lo, c), max(hi, c)
	}
	if len(b.rows) != b.h*len(chars) {
		return Asset{}, &Error{b.file, b.line, fmt.Sprintf("font %s: %d pixel rows, want %d (%d glyphs of %d rows)",
			b.name, len(b.rows), b.h*len(chars), len(chars), b.h)}
	}
	frames := int(hi-lo) + 1
	px := make([]byte, b.w*b.h*frames)
	for i, r := range b.rows {
		if len(r.text) != b.w {
			return Asset{}, &Error{b.file, r.line, fmt.Sprintf("row is %d characters wide, font %s is %d", len(r.text), b.name, b.w)}
		}
		frame := int(chars[i/b.h] - lo)
		for col := 0; col < b.w; col++ {
			if r.text[col] != '.' {
				px[(frame*b.h+i%b.h)*b.w+col] = 1
			}
		}
	}
	data, err := Font(b.w, b.h, int(lo), frames, px)
	if err != nil {
		return Asset{}, &Error{b.file, b.line, err.Error()}
	}
	return Asset{Name: b.name, Type: TypeImage, Data: data, Image: &ImageInfo{W: b.w, H: b.h, Frames: frames, Font: true}}, nil
}

// parseMapDef 解析 map 块里的 tile C N [flipx] [flipy] 和 object C。
func parseMapDef(b *textBlock, f []string, file string, ln int) error {
	if len(f) < 2 || len(f[1]) != 1 || f[1] == "." {
		return &Error{file, ln, f[0] + " needs one character other than '.', for example 'tile # 1' or 'object P'"}
	}
	ch := f[1][0]
	if b.legend == nil {
		b.legend = map[byte]mapDef{}
	}
	if d, ok := b.legend[ch]; ok {
		return &Error{file, ln, fmt.Sprintf("%q is already defined on line %d", string(ch), d.line)}
	}
	if len(b.rows) > 0 {
		return &Error{file, ln, "tile and object lines go before the rows of the map"}
	}
	d := mapDef{line: ln}
	if f[0] == "object" {
		if len(f) != 2 {
			return &Error{file, ln, "object takes one character, for example 'object P'"}
		}
		d.object = true
	} else {
		if len(f) < 3 {
			return &Error{file, ln, "tile takes a character and a frame number from 1, for example 'tile # 1'"}
		}
		n, err := strconv.Atoi(f[2])
		if err != nil || n < 1 || n > 0x0FFF {
			return &Error{file, ln, fmt.Sprintf("bad frame number %q: tiles are numbered 1..4095 (1 is the first frame)", f[2])}
		}
		d.cell = uint16(n)
		for _, flag := range f[3:] {
			switch flag {
			case "flipx":
				d.cell |= 0x1000
			case "flipy":
				d.cell |= 0x2000
			default:
				return &Error{file, ln, fmt.Sprintf("unknown flag %q (use flipx and flipy)", flag)}
			}
		}
	}
	b.legend[ch] = d
	return nil
}

// compileMap 把 map 块编成 GWMP 地图。
func compileMap(b *textBlock) (Asset, error) {
	if len(b.rows) != b.h {
		return Asset{}, &Error{b.file, b.line, fmt.Sprintf("map %s: %d rows, want %d", b.name, len(b.rows), b.h)}
	}
	cells := make([]uint16, 0, b.w*b.h)
	var objects []MapObject
	for r, row := range b.rows {
		if len(row.text) != b.w {
			return Asset{}, &Error{b.file, row.line, fmt.Sprintf("row is %d characters wide, map %s is %d", len(row.text), b.name, b.w)}
		}
		for c := 0; c < b.w; c++ {
			ch := row.text[c]
			if ch == '.' {
				cells = append(cells, 0)
				continue
			}
			d, ok := b.legend[ch]
			if !ok {
				return Asset{}, &Error{b.file, row.line, fmt.Sprintf("column %d: %q is not defined (add 'tile %c N' or 'object %c' above the rows)", c+1, string(ch), ch, ch)}
			}
			if d.object {
				objects = append(objects, MapObject{Kind: ch, Col: c, Row: r})
				cells = append(cells, 0)
			} else {
				cells = append(cells, d.cell)
			}
		}
	}
	if len(objects) > 0xFFFF {
		return Asset{}, &Error{b.file, b.line, "too many objects"}
	}
	return Asset{Name: b.name, Type: TypeMap, Data: EncodeMap(b.w, b.h, cells, objects),
		Map: &MapInfo{W: b.w, H: b.h, Objects: len(objects), Tiles: b.args["tiles"]}}, nil
}
