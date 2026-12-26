package assets

import (
	"encoding/binary"
	"fmt"
	"sort"
)

// 平滑字（GWSF）：每个字形一张 16 级灰度的位图，系统界面按灰度把文字颜色混合到画面上（firmware/apps/ui.c）。
// 字形在构建时由 TrueType 轮廓画成：每个像素 8×8 个采样点，按非零环绕规则判断在不在轮廓里，覆盖率换成 0–15。
// 全部是整数运算。
//
// 格式（小端）：
//
//	文件头 16 字节：magic "GWSF"、行高（像素）、字形数、缺字的前进宽度、基线到行顶的距离、6 字节保留
//	字形表：每个 16 字节，按码位从小到大：码位 u32、位图偏移 u32（从位图区开头算）、宽 u8、高 u8、
//	        位图左边到笔位置的距离 i8、位图顶边到行顶的距离 i8、前进宽度 u8、3 字节保留
//	位图区：每行 (宽 + 1) / 2 字节，高 4 位是左边的像素
const (
	sfMagic    = 0x46535747 // "GWSF"
	sfSamples  = 8          // 每个像素每个方向的采样数
	sfSub      = 256        // 采样点之内的定点精度
	sfHeader   = 16
	sfGlyphRec = 16
)

type sfGlyph struct {
	code    rune
	w, h    int
	x, y    int
	advance int
	alpha   []byte // w*h 个 0–15
}

// sfSize 是一种字号：行高 line 像素，字的大小（每 em 的像素数）ppem，基线在行顶下面 baseline 像素。
type sfSize struct {
	line, ppem, baseline int
}

func floorDiv(a, b int64) int64 {
	q := a / b
	if (a%b != 0) && ((a < 0) != (b < 0)) {
		q--
	}
	return q
}

type sfEdge struct{ x0, y0, x1, y1 int64 }

// rasterize 把字形 g 画成灰度位图。坐标：x 从笔的位置往右，y 从行顶往下，单位是 1/(sfSamples*sfSub) 像素。
func (f *ttFont) rasterize(g int, s sfSize) (sfGlyph, error) {
	cs, err := f.contours(g)
	if err != nil {
		return sfGlyph{}, err
	}
	unit := int64(sfSamples * sfSub)
	// 轮廓的点先乘 2（隐含的中点不会是半个单位），再换成定点像素。
	tx := func(v int64) int64 { return floorDiv(v*int64(s.ppem)*unit, 2*int64(f.upem)) }
	ty := func(v int64) int64 { return int64(s.baseline)*unit - floorDiv(v*int64(s.ppem)*unit, 2*int64(f.upem)) }
	var edges []sfEdge
	for _, c := range cs {
		seq := quadPath(c)
		for i := 0; i+1 < len(seq); {
			a := seq[i]
			if seq[i+1].on {
				b := seq[i+1]
				edges = append(edges, sfEdge{tx(a.x), ty(a.y), tx(b.x), ty(b.y)})
				i++
				continue
			}
			ctrl, b := seq[i+1], seq[i+2]
			// 二次曲线分成 m 段：控制多边形越长分得越多。
			ax, ay, cx, cy, bx, by := tx(a.x), ty(a.y), tx(ctrl.x), ty(ctrl.y), tx(b.x), ty(b.y)
			l := abs64(cx-ax) + abs64(cy-ay) + abs64(bx-cx) + abs64(by-cy)
			m := min(4+l/(unit/2), 32)
			px, py := ax, ay
			for k := int64(1); k <= m; k++ {
				u, v := m-k, k
				qx := floorDiv(u*u*ax+2*u*v*cx+v*v*bx, m*m)
				qy := floorDiv(u*u*ay+2*u*v*cy+v*v*by, m*m)
				edges = append(edges, sfEdge{px, py, qx, qy})
				px, py = qx, qy
			}
			i += 2
		}
	}
	out := sfGlyph{advance: int((int64(f.advance[g])*int64(s.ppem)*2 + int64(f.upem)) / (2 * int64(f.upem)))}
	if len(edges) == 0 {
		return out, nil
	}
	minX, minY, maxX, maxY := edges[0].x0, edges[0].y0, edges[0].x0, edges[0].y0
	for _, e := range edges {
		minX, maxX = min(minX, e.x0, e.x1), max(maxX, e.x0, e.x1)
		minY, maxY = min(minY, e.y0, e.y1), max(maxY, e.y0, e.y1)
	}
	px0, py0 := floorDiv(minX, unit), floorDiv(minY, unit)
	px1, py1 := floorDiv(maxX+unit-1, unit), floorDiv(maxY+unit-1, unit)
	w, h := int(px1-px0), int(py1-py0)
	cov := make([]int, w*h)
	type cross struct {
		x   int64
		dir int
	}
	// 每条边落在哪几行采样点上（中心 yc 在 [ya, yb) 里的行），交点按行放好。
	rows := make([][]cross, h*sfSamples)
	for _, e := range edges {
		if e.y0 == e.y1 {
			continue
		}
		dir, ya, yb, xa, xb := 1, e.y0, e.y1, e.x0, e.x1
		if ya > yb {
			dir, ya, yb, xa, xb = -1, yb, ya, xb, xa
		}
		r0 := floorDiv(ya-sfSub/2+sfSub-1, sfSub)
		r1 := floorDiv(yb-sfSub/2+sfSub-1, sfSub)
		for r := r0; r < r1; r++ {
			yc := r*sfSub + sfSub/2
			i := r - py0*sfSamples
			rows[i] = append(rows[i], cross{xa + floorDiv((yc-ya)*(xb-xa), yb-ya), dir})
		}
	}
	for i, xs := range rows {
		sort.Slice(xs, func(i, j int) bool { return xs[i].x < xs[j].x || xs[i].x == xs[j].x && xs[i].dir < xs[j].dir })
		wind := 0
		row := i / sfSamples
		for k := 0; k+1 < len(xs); k++ {
			wind += xs[k].dir
			if wind == 0 {
				continue
			}
			// 中心落在 [xs[k].x, xs[k+1].x) 里的采样点
			s0 := floorDiv(xs[k].x-sfSub/2+sfSub-1, sfSub)
			s1 := floorDiv(xs[k+1].x-sfSub/2+sfSub-1, sfSub)
			for sx := s0; sx < s1; sx++ {
				cov[row*w+int(floorDiv(sx, sfSamples)-px0)]++
			}
		}
	}
	out.w, out.h, out.x, out.y = w, h, int(px0), int(py0)
	out.alpha = make([]byte, w*h)
	for i, c := range cov {
		out.alpha[i] = byte((c*15 + sfSamples*sfSamples/2) / (sfSamples * sfSamples))
	}
	return out.trim(), nil
}

func abs64(v int64) int64 {
	if v < 0 {
		return -v
	}
	return v
}

// trim 去掉四周全是 0 的行和列。
func (g sfGlyph) trim() sfGlyph {
	at := func(x, y int) byte { return g.alpha[y*g.w+x] }
	x0, y0, x1, y1 := g.w, g.h, -1, -1
	for y := 0; y < g.h; y++ {
		for x := 0; x < g.w; x++ {
			if at(x, y) != 0 {
				x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
			}
		}
	}
	if x1 < 0 {
		return sfGlyph{code: g.code, advance: g.advance}
	}
	t := sfGlyph{code: g.code, w: x1 - x0 + 1, h: y1 - y0 + 1, x: g.x + x0, y: g.y + y0, advance: g.advance}
	for y := y0; y <= y1; y++ {
		t.alpha = append(t.alpha, g.alpha[y*g.w+x0:y*g.w+x1+1]...)
	}
	return t
}

// encodeSmoothFont 把字体 f 里 chars 的字形按字号 s 编成 GWSF；字体里没有的字符不编（界面画成方框）。
func encodeSmoothFont(f *ttFont, chars []rune, s sfSize) ([]byte, error) {
	cs := append([]rune(nil), chars...)
	sort.Slice(cs, func(i, j int) bool { return cs[i] < cs[j] })
	type job struct {
		code rune
		gid  int
	}
	var jobs []job
	for i, c := range cs {
		if g, ok := f.cmap[c]; ok && (i == 0 || c != cs[i-1]) {
			jobs = append(jobs, job{c, g})
		}
	}
	glyphs := make([]sfGlyph, len(jobs))
	errs := make([]error, len(jobs))
	parallel(len(jobs), func(i int) {
		glyphs[i], errs[i] = f.rasterize(jobs[i].gid, s)
		glyphs[i].code = jobs[i].code
	})
	for i, gl := range glyphs {
		if errs[i] != nil {
			return nil, fmt.Errorf("%q: %w", gl.code, errs[i])
		}
		if gl.w > 255 || gl.h > 255 || gl.x < -128 || gl.x > 127 || gl.y < -128 || gl.y > 127 || gl.advance > 255 {
			return nil, fmt.Errorf("%q does not fit the format at %d pixels", gl.code, s.ppem)
		}
	}
	missing := (f.upem*s.ppem*2 + f.upem) / (2 * f.upem) // 方框按一个全角字宽
	out := make([]byte, sfHeader, sfHeader+sfGlyphRec*len(glyphs))
	binary.LittleEndian.PutUint32(out[0:], sfMagic)
	binary.LittleEndian.PutUint16(out[4:], uint16(s.line))
	binary.LittleEndian.PutUint16(out[6:], uint16(len(glyphs)))
	binary.LittleEndian.PutUint16(out[8:], uint16(missing))
	binary.LittleEndian.PutUint16(out[10:], uint16(s.baseline))
	var bitmaps []byte
	for _, g := range glyphs {
		out = binary.LittleEndian.AppendUint32(out, uint32(g.code))
		out = binary.LittleEndian.AppendUint32(out, uint32(len(bitmaps)))
		out = append(out, byte(g.w), byte(g.h), byte(int8(g.x)), byte(int8(g.y)), byte(g.advance), 0, 0, 0)
		stride := (g.w + 1) / 2
		for y := 0; y < g.h; y++ {
			row := make([]byte, stride)
			for x := 0; x < g.w; x++ {
				row[x/2] |= g.alpha[y*g.w+x] << (4 * (1 - x%2))
			}
			bitmaps = append(bitmaps, row...)
		}
	}
	return append(out, bitmaps...), nil
}
