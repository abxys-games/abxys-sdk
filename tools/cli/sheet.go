package main

// Pictures put together for people and AI to look at: several frames on one sheet (gw run --sheet and the sheet
// command in test scripts) and the overview of the assets (gw assets). Text uses the system font of the SDK
// (sdk/src/core/gw_font.c, read from the source embedded in gw), so it looks the same as in games.

import (
	"fmt"
	"regexp"
	"strconv"
	"strings"
	"sync"

	"github.com/abxys-games/abxys-sdk"
	"github.com/abxys-games/abxys-sdk/internal/fb"
)

const (
	sheetGap     = 4                // gap between cells
	sheetLabel   = 11               // height of the label above each cell
	sheetBack    = uint32(0x212021) // background: dark gray
	sheetLabelBg = uint32(0x000084) // background of labels: dark blue
	sheetText    = uint32(0xFFFFFF) // text of labels: white
	maxSheet     = 64               // most cells on one sheet
	sheetWidth   = 1300             // maximum width of a sheet (the cell width determines how many cells fit in a row)
)

var (
	fontOnce  sync.Once
	fontRows  [][7]uint8 // glyphs of ASCII 32..126, the low 5 bits of each row
	fontRowRE = regexp.MustCompile(`R\(([_X]), ([_X]), ([_X]), ([_X]), ([_X])\)`)
)

// systemFont parses the glyph table in gw_font.c.
func systemFont() [][7]uint8 {
	fontOnce.Do(func() {
		src, err := gwgo.Sources.ReadFile("sdk/src/core/gw_font.c")
		if err != nil {
			return
		}
		ms := fontRowRE.FindAllStringSubmatch(string(src), -1)
		for g := 0; (g+1)*7 <= len(ms); g++ {
			var rows [7]uint8
			for r := 0; r < 7; r++ {
				for b := 1; b <= 5; b++ {
					if ms[g*7+r][b] == "X" {
						rows[r] |= 1 << (5 - b)
					}
				}
			}
			fontRows = append(fontRows, rows)
		}
	})
	return fontRows
}

// drawText writes one line of text on f in the system font (6×8 per character). Parts outside the picture are
// not drawn.
func drawText(f *fb.Frame, x, y int, text string, color uint32) {
	font := systemFont()
	for _, ch := range text {
		if ch < 32 || int(ch-32) >= len(font) {
			ch = '?'
		}
		if int(ch-32) < len(font) {
			for r, bits := range font[ch-32] {
				for c := 0; c < 5; c++ {
					if bits>>(4-c)&1 != 0 {
						setPixel(f, x+c, y+r, color)
					}
				}
			}
		}
		x += 6
	}
}

func setPixel(f *fb.Frame, x, y int, c uint32) {
	if x >= 0 && y >= 0 && x < f.W && y < f.H {
		f.Pix[y*f.W+x] = c
	}
}

func fillRect(f *fb.Frame, x, y, w, h int, c uint32) {
	for yy := y; yy < y+h; yy++ {
		for xx := x; xx < x+w; xx++ {
			setPixel(f, xx, yy, c)
		}
	}
}

// blitFrame draws src at (x, y) on f, enlarged scale times.
func blitFrame(f *fb.Frame, src *fb.Frame, x, y, scale int) {
	for sy := 0; sy < src.H*scale; sy++ {
		for sx := 0; sx < src.W*scale; sx++ {
			setPixel(f, x+sx, y+sy, src.Pix[(sy/scale)*src.W+sx/scale])
		}
	}
}

// sheetCell is the maximum width of a cell. Wider pictures are reduced by a whole number; otherwise only one
// native picture 720 wide would fit in a row and the sheet would be a long strip.
const sheetCell = 430

// shrink reduces a picture to 1/k, averaging each k×k block of pixels.
func shrink(f *fb.Frame, k int) *fb.Frame {
	out := &fb.Frame{W: f.W / k, H: f.H / k}
	out.Pix = make([]uint32, out.W*out.H)
	for y := range out.H {
		for x := range out.W {
			var r, g, b uint32
			for i := range k * k {
				p := f.Pix[(y*k+i/k)*f.W+x*k+i%k]
				r, g, b = r+p>>16&255, g+p>>8&255, b+p&255
			}
			n := uint32(k * k)
			out.Pix[y*out.W+x] = r/n<<16 | g/n<<8 | b/n
		}
	}
	return out
}

// contactSheet puts frames of the same size on one sheet, left to right and top to bottom, with a label (such
// as the frame number) above each cell.
func contactSheet(frames []*fb.Frame, labels []string) *fb.Frame {
	if len(frames) == 0 {
		return &fb.Frame{W: 1, H: 1, Pix: []uint32{sheetBack}}
	}
	if k := (frames[0].W + sheetCell - 1) / sheetCell; k > 1 && len(frames) > 1 {
		small := make([]*fb.Frame, len(frames))
		for i, f := range frames {
			small[i] = shrink(f, k)
		}
		frames = small
	}
	w, h := frames[0].W, frames[0].H
	cols := max(1, min(len(frames), (sheetWidth-sheetGap)/(w+sheetGap)))
	rows := (len(frames) + cols - 1) / cols
	out := &fb.Frame{W: sheetGap + cols*(w+sheetGap), H: sheetGap + rows*(h+sheetLabel+sheetGap)}
	out.Pix = make([]uint32, out.W*out.H)
	for i := range out.Pix {
		out.Pix[i] = sheetBack
	}
	for i, fr := range frames {
		x := sheetGap + i%cols*(w+sheetGap)
		y := sheetGap + i/cols*(h+sheetLabel+sheetGap)
		fillRect(out, x, y, w, sheetLabel, sheetLabelBg)
		drawText(out, x+2, y+2, labels[i], sheetText)
		blitFrame(out, fr, x, y+sheetLabel, 1)
	}
	return out
}

// sheetSpec is the argument of gw run --sheet: one picture every Every frames from frame From to frame To, put
// together in Path.
type sheetSpec struct {
	From   int    `json:"from"`
	To     int    `json:"to"`
	Every  int    `json:"every"`
	Path   string `json:"path"`
	Frames []int  `json:"frames"` // frames actually on the sheet (fewer if the game exits early)
}

// parseSheet parses FROM-TO[/EVERY]:FILE.png.
func parseSheet(v string) (*sheetSpec, error) {
	bad := fmt.Errorf("--sheet wants FROM-TO[/EVERY]:FILE.png, for example 1-60/5:walk.png, got %q", v)
	rng, path, ok := strings.Cut(v, ":")
	if !ok || path == "" {
		return nil, bad
	}
	s := &sheetSpec{Every: 1, Path: path}
	if r, e, ok := strings.Cut(rng, "/"); ok {
		n, err := strconv.Atoi(e)
		if err != nil || n < 1 {
			return nil, bad
		}
		rng, s.Every = r, n
	}
	a, b, ok := strings.Cut(rng, "-")
	var err1, err2 error
	s.From, err1 = strconv.Atoi(a)
	s.To, err2 = strconv.Atoi(b)
	if !ok || err1 != nil || err2 != nil || s.From < 1 || s.To < s.From {
		return nil, bad
	}
	if (s.To-s.From)/s.Every+1 > maxSheet {
		return nil, fmt.Errorf("--sheet %s takes %d frames, at most %d fit in one sheet; use a larger /EVERY", rng, (s.To-s.From)/s.Every+1, maxSheet)
	}
	return s, nil
}

// want lists the numbers of the frames to put on the sheet.
func (s *sheetSpec) want() []int {
	var out []int
	for f := s.From; f <= s.To; f += s.Every {
		out = append(out, f)
	}
	return out
}
