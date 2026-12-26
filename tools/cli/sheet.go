package main

// 给人和 AI 看的拼图：连续多帧拼成一张（gw run --sheet、测试脚本的 sheet 命令）和素材总览（gw assets）。
// 文字用 SDK 的系统字体（sdk/src/core/gw_font.c，从嵌在 gw 里的源码读），和游戏里看到的字一样。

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
	sheetGap     = 4                // 格子之间的空隙
	sheetLabel   = 11               // 每格上方写标签的高度
	sheetBack    = uint32(0x212021) // 底色：深灰
	sheetLabelBg = uint32(0x000084) // 标签的底：深蓝
	sheetText    = uint32(0xFFFFFF) // 标签的字：白
	maxSheet     = 64               // 一张拼图最多的格子数
	sheetWidth   = 1300             // 拼图的宽度上限（按格子的宽度决定一行几格）
)

var (
	fontOnce  sync.Once
	fontRows  [][7]uint8 // ASCII 32..126 的字形，每行低 5 位
	fontRowRE = regexp.MustCompile(`R\(([_X]), ([_X]), ([_X]), ([_X]), ([_X])\)`)
)

// systemFont 解析 gw_font.c 里的字形表。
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

// drawText 用系统字体在 f 上写一行字（每字 6×8），超出边界的部分不画。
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

// blitFrame 把 src 按 scale 倍放大画到 f 的 (x, y)。
func blitFrame(f *fb.Frame, src *fb.Frame, x, y, scale int) {
	for sy := 0; sy < src.H*scale; sy++ {
		for sx := 0; sx < src.W*scale; sx++ {
			setPixel(f, x+sx, y+sy, src.Pix[(sy/scale)*src.W+sx/scale])
		}
	}
}

// sheetCell 是一格最宽多少：再宽的画面按整数倍缩小，不然原生 720 宽的一行只放得下一张，拼成一长条。
const sheetCell = 430

// shrink 把画面缩小到 1/k，每 k×k 个像素取平均。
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

// contactSheet 把同样大小的几帧拼成一张：从左到右、从上到下，每格上方写它的标签（帧号等）。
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

// sheetSpec 是 gw run --sheet 的参数：从第 From 帧到第 To 帧，每 Every 帧取一张，拼成 Path。
type sheetSpec struct {
	From   int    `json:"from"`
	To     int    `json:"to"`
	Every  int    `json:"every"`
	Path   string `json:"path"`
	Frames []int  `json:"frames"` // 实际拼进去的帧（游戏提前退出时会少）
}

// parseSheet 解析 FROM-TO[/EVERY]:FILE.png。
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

// frames 列出要拼进去的帧号。
func (s *sheetSpec) want() []int {
	var out []int
	for f := s.From; f <= s.To; f += s.Every {
		out = append(out, f)
	}
	return out
}
