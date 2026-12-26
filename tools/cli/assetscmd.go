package main

// gw assets：编译 assets/，列出每个资源，并把全部图像画成一张总览图（build/assets.png），
// 给人和 AI 检查素材画得对不对、帧切得对不对、动画和元数据写得对不对，不用写代码把它们画出来。

import (
	"encoding/binary"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/abxys-games/abxys-sdk/internal/fb"
	"github.com/abxys-games/abxys-sdk/tools/assets"
)

type assetItem struct {
	Name   string `json:"name"`
	Const  string `json:"const"` // assets.h 里的常量名
	Type   string `json:"type"`  // image、palette、sound、map、font、data
	Bytes  int    `json:"bytes"` // 资源数据的大小（进游戏包的字节数）
	Width  int    `json:"width,omitempty"`
	Height int    `json:"height,omitempty"`
	Frames int    `json:"frames,omitempty"`
	Colors int    `json:"colors,omitempty"` // 调色板的颜色数；自带调色板的图像也有
	// 高清图像（NAME@2x.png）：包里有哪几种密度；像素放在系统的高清内存里，不占游戏的堆（HeapBytes 是 0）
	Densities []int `json:"densities,omitempty"`
	// 地图：Width、Height 是列数和行数
	Objects int `json:"objects,omitempty"`
	// 点阵字体：Height 是行高；源码里用到、字体里却没有的字符（画出来是空心框）
	Glyphs  int    `json:"glyphs,omitempty"`
	Missing string `json:"missing,omitempty"`
	// 声音
	Kind       string `json:"kind,omitempty"` // sfx（常驻内存）或 music（流式播放）
	DurationMS int    `json:"duration_ms,omitempty"`
	LoopMS     int    `json:"loop_ms,omitempty"` // 循环点（音乐的前奏之后），0 是从头循环
	Note       string `json:"note,omitempty"`    // 可疑之处，例如各声部长短不一
	// 图像的元数据（素材里写的）
	Origin []int         `json:"origin,omitempty"`
	Box    []int         `json:"box,omitempty"`
	Anims  []assets.Anim `json:"anims,omitempty"`
	// 堆：图像和音效第一次用到时，系统把它缓存进游戏的堆，占这么多字节（音乐和数据不缓存）。
	HeapBytes int `json:"heap_bytes,omitempty"`
}

type assetsResult struct {
	Project string      `json:"project"`
	Image   string      `json:"image"` // 总览图
	Assets  []assetItem `json:"assets"`
	// 全部图像和音效都缓存后占用的堆（gw_preload_all 之后），game.json 的 heap 至少要这么多。
	HeapBytes int `json:"heap_bytes"`
}

func cmdAssets(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("assets")
	outPath := fs.String("o", "", "write the overview image here (default build/assets.png)")
	pos, code, done := parseArgs(fs, "assets", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("assets")
	res := &assetsResult{Project: dir, Assets: []assetItem{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printAssets(w, res) })
	}
	m, p := loadManifest(dir) // 档位决定图像的颜色怎么存
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	list, err := assets.CompileDirDensities(filepath.Join(dir, "assets"), m.tier(), assetDensities(dir, m.Tier))
	if err != nil {
		out.fail(exitFailed, problem{Code: "assets.failed", Message: err.Error(), Fix: "fix the asset files under assets/"})
		return finish()
	}
	palettes := map[string][]uint32{}
	for _, a := range list {
		if a.Type == assets.TypePalette && len(a.Data) >= 8 {
			first, n := int(binary.LittleEndian.Uint16(a.Data[4:])), int(binary.LittleEndian.Uint16(a.Data[6:]))
			pal := make([]uint32, first+n)
			for i := 0; i < n && 8+4*i+3 < len(a.Data); i++ {
				pal[first+i] = binary.LittleEndian.Uint32(a.Data[8+4*i:]) & 0xFFFFFF
			}
			palettes[a.Name] = pal
		}
	}
	images := map[string]assets.Asset{}
	for _, a := range list {
		if a.Type == assets.TypeImage {
			images[a.Name] = a
		}
	}
	var rows []overviewRow
	for _, a := range list {
		it := assetItem{Name: a.Name, Const: "ASSET_" + assets.Ident(a.Name), Bytes: len(a.Data), Note: a.Note}
		switch a.Type {
		case assets.TypeImage:
			it.Type = "image"
			w, h, frames, px, own, err := assets.ParseImage(a.Data)
			hd := false
			if err != nil {
				if w, h, frames, it.Densities, px, own, err = assets.ParseImageRGBA(a.Data); err != nil {
					continue
				}
				hd = true
			}
			it.Width, it.Height, it.Frames = w, h, frames
			if !hd {
				it.HeapBytes = heapCost(len(a.Data) + 16)
			}
			if own != nil {
				it.Colors = len(own) - 1
			}
			if m := a.Image; m != nil {
				if m.Origin != nil {
					it.Origin = m.Origin[:]
				}
				if m.Box != nil {
					it.Box = m.Box[:]
				}
				it.Anims = m.Anims
			}
			rows = append(rows, imageRow(a, w, h, frames, px, own, palettes))
		case assets.TypePalette:
			it.Type = "palette"
			if len(a.Data) >= 8 {
				it.Colors = int(binary.LittleEndian.Uint16(a.Data[6:]))
			}
			rows = append(rows, paletteRow(a.Name, palettes[a.Name]))
		case assets.TypeSound:
			it.Type = "sound"
			if len(a.Data) >= 16 {
				n := int(binary.LittleEndian.Uint32(a.Data[4:]))
				block := int(binary.LittleEndian.Uint16(a.Data[10:]))
				it.DurationMS = n * 1000 / assets.SoundRate
				it.Kind = "sfx"
				if binary.LittleEndian.Uint16(a.Data[12:]) == assets.SoundMusic {
					it.Kind = "music"
					it.LoopMS = int(binary.LittleEndian.Uint16(a.Data[14:])) * (block - 4) * 2 * 1000 / assets.SoundRate
				} else {
					it.HeapBytes = heapCost(len(a.Data))
				}
			}
		case assets.TypeFont:
			it.Type = "font"
			if f := a.Font; f != nil {
				it.Height, it.Glyphs, it.Missing = f.Height, f.Glyphs, string(f.Missing)
				it.HeapBytes = heapCost(len(a.Data) + 16)
				rows = append(rows, fontRow(a))
			}
		case assets.TypeTFont:
			it.Type = "smooth font"
			if f := a.Font; f != nil {
				it.Height, it.Glyphs, it.Missing = f.Height, f.Glyphs, string(f.Missing)
				if m.Tier != "modern" { // 现代档的平滑字放在系统的高清内存里，不占游戏的堆
					it.HeapBytes = heapCost(len(a.Data) + 16)
				}
				rows = append(rows, tfontRow(a))
			}
		case assets.TypeMap:
			it.Type = "map"
			if m := a.Map; m != nil {
				it.Width, it.Height, it.Objects = m.W, m.H, m.Objects
				rows = append(rows, mapRow(a, images, palettes))
			}
		default:
			it.Type = "data"
		}
		res.HeapBytes += it.HeapBytes
		res.Assets = append(res.Assets, it)
	}
	res.Image = *outPath
	if res.Image == "" {
		res.Image = filepath.Join(dir, "build", "assets.png")
	}
	if err := os.MkdirAll(filepath.Dir(res.Image), 0o755); err != nil {
		out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
		return finish()
	}
	if err := overview(rows).WritePNG(res.Image); err != nil {
		out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
	}
	return finish()
}

// heapCost 与 firmware/runtime/heap.h 的 HEAP_COST 相同：8 字节块头加按 8 向上取整的大小。
func heapCost(bytes int) int { return 8 + (bytes+7)&^7 }

func printAssets(w io.Writer, res *assetsResult) {
	for _, a := range res.Assets {
		var detail string
		switch a.Type {
		case "image":
			detail = fmt.Sprintf("%dx%d, %d frame(s)", a.Width, a.Height, a.Frames)
			if a.Origin != nil {
				detail += fmt.Sprintf(", origin %d,%d", a.Origin[0], a.Origin[1])
			}
			if a.Box != nil {
				detail += fmt.Sprintf(", box %d,%d %dx%d", a.Box[0], a.Box[1], a.Box[2], a.Box[3])
			}
			for _, x := range a.Anims {
				detail += fmt.Sprintf(", anim %s %d-%d@%d", x.Name, x.First, x.First+x.Count-1, x.Ticks)
			}
		case "palette":
			detail = fmt.Sprintf("%d colors", a.Colors)
		case "map":
			detail = fmt.Sprintf("%dx%d cells, %d object(s)", a.Width, a.Height, a.Objects)
		case "font":
			detail = fmt.Sprintf("%d px lines, %d glyph(s)", a.Height, a.Glyphs)
			if a.Missing != "" {
				detail += fmt.Sprintf("; not in the font: %s", a.Missing)
			}
		case "sound":
			detail = fmt.Sprintf("%s, %d ms", a.Kind, a.DurationMS)
			if a.LoopMS > 0 {
				detail += fmt.Sprintf(", loops from %d ms", a.LoopMS)
			}
		}
		fmt.Fprintf(w, "%-24s %-8s %7d bytes  %s\n", a.Name, a.Type, a.Bytes, detail)
		if a.Note != "" {
			fmt.Fprintf(w, "    note: %s\n", a.Note)
		}
	}
	fmt.Fprintf(w, "%d assets; cached images, fonts and sounds take %d bytes of heap\n", len(res.Assets), res.HeapBytes)
	fmt.Fprintf(w, "overview: %s\n", res.Image)
}

// ---- 总览图：每个图像一行，先写名字和大小，再把各帧放大画出来（透明处是棋盘格）；调色板画成色块 ----

type overviewRow struct {
	label  string
	frames []*fb.Frame
	scale  int
}

const overviewWidth = 960

// imageRow 把一张图像的各帧画出来。颜色：自带调色板的用它自己的；文本像素图写了 palette= 的先套上那个调色板；
// 字体的笔画画成白色。
func imageRow(a assets.Asset, w, h, frames int, px []byte, own []uint32, palettes map[string][]uint32) overviewRow {
	def := assets.DefaultPalette()
	var pal [256]uint32
	for i, c := range def {
		pal[i] = fb.Pack(c.R, c.G, c.B)
	}
	if a.Image != nil && a.Image.Palette != "" {
		for i, c := range palettes[a.Image.Palette] {
			if i > 0 && i < 256 {
				pal[i] = c
			}
		}
	}
	font := a.Image != nil && a.Image.Font
	label := fmt.Sprintf("%s %dx%d", a.Name, w, h)
	if frames > 1 {
		label += fmt.Sprintf(" x%d", frames)
	}
	scale := max(1, min(4, 48/max(w, h)))
	row := overviewRow{label: label, scale: scale}
	for f := 0; f < frames; f++ {
		fr := &fb.Frame{W: w, H: h, Pix: make([]uint32, w*h)}
		for i := range fr.Pix {
			v := px[f*w*h+i]
			switch {
			case v == 0:
				fr.Pix[i] = checker(i%w, i/w)
			case font:
				fr.Pix[i] = 0xFFFFFF
			case own != nil && int(v) < len(own):
				fr.Pix[i] = own[v]
			case own != nil:
				fr.Pix[i] = checker(i%w, i/w)
			default:
				fr.Pix[i] = pal[v]
			}
		}
		// 元数据：原点画成品红的点，碰撞框画成青色的框（只在第一帧上画，免得挡住画面）。
		if f == 0 && a.Image != nil {
			if b := a.Image.Box; b != nil {
				for x := b[0]; x < b[0]+b[2]; x++ {
					setPixel(fr, x, b[1], 0x00FFFF)
					setPixel(fr, x, b[1]+b[3]-1, 0x00FFFF)
				}
				for y := b[1]; y < b[1]+b[3]; y++ {
					setPixel(fr, b[0], y, 0x00FFFF)
					setPixel(fr, b[0]+b[2]-1, y, 0x00FFFF)
				}
			}
			if o := a.Image.Origin; o != nil {
				setPixel(fr, o[0], o[1], 0xFF00FF)
			}
		}
		row.frames = append(row.frames, fr)
	}
	return row
}

func paletteRow(name string, pal []uint32) overviewRow {
	row := overviewRow{label: fmt.Sprintf("%s (palette, %d colors)", name, max(0, len(pal)-1)), scale: 1}
	for i := 1; i < len(pal); i++ {
		sw := &fb.Frame{W: 12, H: 12, Pix: make([]uint32, 144)}
		for j := range sw.Pix {
			sw.Pix[j] = pal[i]
		}
		row.frames = append(row.frames, sw)
	}
	return row
}

func checker(x, y int) uint32 {
	if (x/4+y/4)%2 == 0 {
		return 0x848284
	}
	return 0x6B696B
}

func overview(rows []overviewRow) *fb.Frame {
	// 先排版：每行的帧从左到右，放不下时换行。
	type placed struct {
		f    *fb.Frame
		x, y int
		s    int
	}
	var items []placed
	var texts []struct {
		x, y int
		s    string
	}
	y := sheetGap
	for _, r := range rows {
		texts = append(texts, struct {
			x, y int
			s    string
		}{sheetGap, y, strings.TrimSpace(r.label)})
		y += 10
		x, lineH := sheetGap, 0
		for _, f := range r.frames {
			w, h := f.W*r.scale, f.H*r.scale
			if x > sheetGap && x+w > overviewWidth-sheetGap {
				x, y = sheetGap, y+lineH+2
				lineH = 0
			}
			items = append(items, placed{f, x, y, r.scale})
			x += w + 2
			lineH = max(lineH, h)
		}
		y += lineH + sheetGap*2
	}
	out := &fb.Frame{W: overviewWidth, H: max(y, 16)}
	out.Pix = make([]uint32, out.W*out.H)
	for i := range out.Pix {
		out.Pix[i] = sheetBack
	}
	for _, t := range texts {
		drawText(out, t.x, t.y, t.s, sheetText)
	}
	for _, it := range items {
		blitFrame(out, it.f, it.x, it.y, it.s)
	}
	return out
}

// mapRow 用地图的瓦片图（tiles=NAME）把整张地图画出来，物体画成它的字符；没有瓦片图时非空的格子画成灰块。
func mapRow(a assets.Asset, images map[string]assets.Asset, palettes map[string][]uint32) overviewRow {
	d := a.Data
	w, h := int(binary.LittleEndian.Uint16(d[4:])), int(binary.LittleEndian.Uint16(d[6:]))
	nobj := int(binary.LittleEndian.Uint16(d[8:]))
	tw, th := 8, 8
	var tiles []*fb.Frame
	if t, ok := images[a.Map.Tiles]; ok {
		if tw2, th2, frames, px, own, err := assets.ParseImage(t.Data); err == nil {
			tw, th = tw2, th2
			tiles = imageRow(t, tw2, th2, frames, px, own, palettes).frames
		}
	}
	out := &fb.Frame{W: w * tw, H: h * th, Pix: make([]uint32, w*tw*h*th)}
	for i := range out.Pix {
		out.Pix[i] = checker(i%out.W, i/out.W)
	}
	for r := 0; r < h; r++ {
		for c := 0; c < w; c++ {
			cell := binary.LittleEndian.Uint16(d[12+2*(r*w+c):])
			n := int(cell & 0x0FFF)
			if n == 0 {
				continue
			}
			if n-1 >= len(tiles) {
				fillRect(out, c*tw, r*th, tw, th, 0x848284)
				continue
			}
			src := tiles[n-1]
			for y := 0; y < th; y++ {
				for x := 0; x < tw; x++ {
					sx, sy := x, y
					if cell&0x1000 != 0 {
						sx = tw - 1 - x
					}
					if cell&0x2000 != 0 {
						sy = th - 1 - y
					}
					// imageRow 把透明画成了棋盘格：地图上透明处保留底下的棋盘格，效果相同
					setPixel(out, c*tw+x, r*th+y, src.Pix[sy*tw+sx])
				}
			}
		}
	}
	at := 12 + 2*w*h
	for i := 0; i < nobj && at+6*i+6 <= len(d); i++ {
		o := d[at+6*i:]
		col, row := int(binary.LittleEndian.Uint16(o[2:])), int(binary.LittleEndian.Uint16(o[4:]))
		drawText(out, col*tw+(tw-5)/2, row*th+(th-7)/2, string(rune(o[0])), 0xFF00FF)
	}
	label := fmt.Sprintf("%s (map %dx%d, %d objects)", a.Name, w, h, nobj)
	return overviewRow{label: label, frames: []*fb.Frame{out}, scale: 1}
}

// fontRow 把点阵字体的全部字形排成一行（白字），每个字形按它的宽度画。
// tfontRow 把平滑字 1 倍的字形画成灰度，每个字形一格（行高 × 前进宽度）。
func tfontRow(a assets.Asset) overviewRow {
	d := a.Data
	line, n := int(binary.LittleEndian.Uint16(d[6:])), int(binary.LittleEndian.Uint16(d[10:]))
	table := int(binary.LittleEndian.Uint32(d[16:]))
	row := overviewRow{label: fmt.Sprintf("%s (smooth font, %d px lines, %d glyphs)", a.Name, line, n), scale: max(1, min(3, 24/max(line, 1)))}
	for i := 0; i < n; i++ {
		adv := (int(int32(binary.LittleEndian.Uint32(d[32+8*i+4:]))) + 0xFFFF) >> 16
		g := d[table+12*i:]
		off := int(binary.LittleEndian.Uint32(g[0:]))
		w, h := int(binary.LittleEndian.Uint16(g[4:])), int(binary.LittleEndian.Uint16(g[6:]))
		gx, gy := int(int16(binary.LittleEndian.Uint16(g[8:]))), int(int16(binary.LittleEndian.Uint16(g[10:])))
		f := &fb.Frame{W: max(adv, 1), H: line, Pix: make([]uint32, max(adv, 1)*line)}
		for j := range f.Pix {
			f.Pix[j] = sheetLabelBg
		}
		for y := 0; y < h; y++ {
			for x := 0; x < w; x++ {
				px, py := gx+x, gy+y
				if px < 0 || py < 0 || px >= f.W || py >= f.H {
					continue
				}
				a := uint32(d[off+y*w+x])
				bg := f.Pix[py*f.W+px]
				mix := func(sh uint) uint32 { return ((bg>>sh&0xFF)*(255-a) + 0xFF*a) / 255 << sh }
				f.Pix[py*f.W+px] = mix(16) | mix(8) | mix(0)
			}
		}
		row.frames = append(row.frames, f)
	}
	return row
}

func fontRow(a assets.Asset) overviewRow {
	d := a.Data
	h, n := int(binary.LittleEndian.Uint16(d[4:])), int(binary.LittleEndian.Uint16(d[6:]))
	bitmaps := 12 + 12*n
	row := overviewRow{label: fmt.Sprintf("%s (font, %d px, %d glyphs)", a.Name, h, n), scale: max(1, min(3, 24/max(h, 1)))}
	for i := 0; i < n; i++ {
		e := d[12+12*i:]
		off, w := int(binary.LittleEndian.Uint32(e[4:])), int(e[8])
		f := &fb.Frame{W: max(w, 1), H: h, Pix: make([]uint32, max(w, 1)*h)}
		for j := range f.Pix {
			f.Pix[j] = sheetLabelBg
		}
		stride := (w + 7) / 8
		for y := 0; y < h; y++ {
			for x := 0; x < w; x++ {
				if b := bitmaps + off + y*stride + x/8; b < len(d) && d[b]&(0x80>>(x%8)) != 0 {
					f.Pix[y*f.W+x] = 0xFFFFFF
				}
			}
		}
		row.frames = append(row.frames, f)
	}
	return row
}
