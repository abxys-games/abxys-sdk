package main

// gw assets compiles assets/, lists every asset and draws all images on one overview sheet (build/assets.png).
// People and AI can check that the assets are drawn right, that frames are cut right, and that animations and
// metadata are right, without writing code to draw them.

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
	Const  string `json:"const"` // name of the constant in assets.h
	Type   string `json:"type"`  // image, palette, sound, map, font, data
	Bytes  int    `json:"bytes"` // size of the asset data (bytes in the game package)
	Width  int    `json:"width,omitempty"`
	Height int    `json:"height,omitempty"`
	Frames int    `json:"frames,omitempty"`
	Colors int    `json:"colors,omitempty"` // number of colors in the palette, also for images with their own palette
	// hd images (NAME@2x.png): the densities in the package. Their pixels go to the HD memory of the system,
	// not to the heap of the game (HeapBytes is 0)
	Densities []int `json:"densities,omitempty"`
	// Maps: Width and Height are columns and rows
	Objects int `json:"objects,omitempty"`
	// Fonts: Height is the line height; Missing holds the characters that the source code uses but the font
	// does not have (drawn as an empty box)
	Glyphs  int    `json:"glyphs,omitempty"`
	Missing string `json:"missing,omitempty"`
	// Sounds
	Kind       string `json:"kind,omitempty"` // sfx (stays in memory) or music (streamed)
	DurationMS int    `json:"duration_ms,omitempty"`
	LoopMS     int    `json:"loop_ms,omitempty"` // loop point (after the intro of a piece of music), 0 loops from the beginning
	Note       string `json:"note,omitempty"`    // something suspicious, for example voices of different lengths
	// Metadata of images (written in the assets)
	Origin []int         `json:"origin,omitempty"`
	Box    []int         `json:"box,omitempty"`
	Anims  []assets.Anim `json:"anims,omitempty"`
	// Heap: the system caches an image or sound effect in the heap of the game when it is first used, taking
	// this many bytes (music and data are not cached).
	HeapBytes int `json:"heap_bytes,omitempty"`
}

type assetsResult struct {
	Project string      `json:"project"`
	Image   string      `json:"image"` // overview sheet
	Assets  []assetItem `json:"assets"`
	// Heap used when all images and sound effects are cached (after gw_preload_all). heap in game.json must be
	// at least this much.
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
	m, p := loadManifest(dir) // the profile determines how image colors are stored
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
					out.fail(exitFailed, problem{Code: "assets.failed", Message: a.Name + ": " + err.Error(), Fix: "report this to gwgo: the image was compiled wrong"})
					return finish()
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
				if m.Tier != "modern" { // in the modern profile smooth text is in the HD memory of the system, not in the heap of the game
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

// heapCost is the same as HEAP_COST in firmware/runtime/heap.h: an 8-byte block header plus the size rounded up
// to a multiple of 8.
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

// ---- Overview sheet: one row per image, with its name and size first and then its frames enlarged
// (transparent parts are a checkerboard); palettes are drawn as color swatches ----

type overviewRow struct {
	label  string
	frames []*fb.Frame
	scale  int
}

const overviewWidth = 960

// imageRow draws the frames of an image. Colors: an image with its own palette uses that one; text pixel art
// with palette= uses the palette it names; the strokes of a font are white.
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
		// Metadata: the origin is a magenta dot and the collision box a cyan frame (only on the first frame, to
		// keep the others clear).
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
	// Layout first: the frames of each row go from left to right and wrap when they do not fit.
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

// mapRow draws the whole map with its tile image (tiles=NAME), and objects as their characters. Without a tile
// image, cells that are not empty are gray blocks.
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
					// imageRow drew the transparent parts as a checkerboard, so they look the same as the
					// checkerboard below the map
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

// tfontRow draws the 1x glyphs of a smooth font in grayscale, one cell per glyph (line height × advance).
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

// fontRow draws all glyphs of a bitmap font in one row (white strokes), each at its own width.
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
