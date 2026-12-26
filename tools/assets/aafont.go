package assets

import (
	"encoding/binary"
	"fmt"
	"path/filepath"
	"runtime"
	"sort"
	"sync"
)

// 高清模式的平滑字（docs/roadmap.md 的 H-2）：TrueType 轮廓按“字号 × 密度”画成 8 位覆盖率的字形，度量不经 hinting。
//
// 字号是每 em 的逻辑像素数（和 CSS 的 font-size 一样），至少 6，字号 × 密度（em 的物理像素数）不超过 256。原生模式的
// 坐标就是物理像素，按密度 1 画，字号也就是物理像素：大屏上的标题要 100 号以上。行高是 hhea 的 ascender − descender + lineGap，
// 基线到行顶的距离是 ascender，都按字号换算后四舍五入成整数逻辑像素。原因：AI 熟悉 CSS 的字号；行在逻辑坐标里排，
// 各密度下的排布相同。密度 d 下按 em = 字号 × d 个物理像素画，基线在行顶下“基线 × d”个物理像素处；字形的位图、
// 位图左上角相对笔的位置和行顶的偏移都是物理像素。前进宽度是 16.16 的逻辑像素，只和字号有关，所以量出的宽度
// 在各密度下相同。
//
// 栅格化：二次曲线均分成线段，段数按曲线偏离弦的程度定，偏差不超过 1/64 像素；每条线段按带符号的面积累加到它
// 经过的像素上（每个像素记下边穿过的高度，以及高度乘边在像素里的横向位置），再逐行从左到右累加出覆盖率，取绝对值、
// 截到 1 后换成 0–255。同向重叠的轮廓截成全覆盖，反向的（字里的洞）相互抵消。全部是整数运算，同一个字体文件
// 在任何机器上画出的字形逐字节相同。

const (
	aaSub     = 256               // 每个物理像素的定点单位
	aaFull    = 2 * aaSub * aaSub // 一个像素全覆盖时累加出的值
	aaMinSize = 6
	aaMaxEm   = 256 // em 最多这么多物理像素
	aaMaxDens = 4
)

// aaMetrics 是一种字号的行：都是逻辑像素。
type aaMetrics struct {
	size, line, baseline int
}

// aaGlyph 是一个字形在某个密度下的样子。
type aaGlyph struct {
	code    rune
	advance int32 // 前进宽度，16.16 的逻辑像素
	w, h    int   // 位图大小，物理像素
	x, y    int   // 位图左上角：相对笔的位置、相对行顶，物理像素
	alpha   []byte
}

// roundDiv 是 a / b 四舍五入（b > 0）。
func roundDiv(a, b int64) int64 { return floorDiv(2*a+b, 2*b) }

func (f *ttFont) aaMetrics(size int) aaMetrics {
	s, u := int64(size), int64(f.upem)
	return aaMetrics{
		size:     size,
		line:     int(roundDiv(s*int64(f.ascent-f.descent+f.lineGap), u)),
		baseline: int(roundDiv(s*int64(f.ascent), u)),
	}
}

// aaAdvance 是字形 g 在字号 size 下的前进宽度（16.16 的逻辑像素）。
func (f *ttFont) aaAdvance(g, size int) int32 {
	return int32(roundDiv(int64(f.advance[g])*int64(size)<<16, int64(f.upem)))
}

// aaRaster 是一个字形的累加表：每行 w+1 格（边正好在右边界上时落在第 w 格）。
type aaRaster struct {
	w, h        int
	cover, area []int64
}

// cell 把一段不跨列的边（行内坐标，ya < yb）加到第 row 行第 col 格。fx 是边两端在格里的横向位置（0..aaSub）。
func (r *aaRaster) cell(row int, col int64, fxa, fxb, dy, dir int64) {
	i := row*(r.w+1) + int(col)
	r.cover[i] += dir * dy
	r.area[i] += dir * dy * (fxa + fxb)
}

// rowSegment 加一段在第 row 行里的边：(xa, ya) 到 (xb, yb)，y 是行内坐标，0 ≤ ya < yb ≤ aaSub。在列的边界上切开。
func (r *aaRaster) rowSegment(row int, xa, ya, xb, yb, dir int64) {
	step := int64(1)
	if xb < xa {
		step = -1
	}
	px, py := xa, ya
	for {
		// 下一个列边界：往右是 px 之后的第一个，往左是 px 之前的第一个。
		var k int64
		if step > 0 {
			k = floorDiv(px, aaSub)*aaSub + aaSub
		} else {
			k = floorDiv(px+aaSub-1, aaSub)*aaSub - aaSub
		}
		if step > 0 && k >= xb || step < 0 && k <= xb {
			col := floorDiv(min(px, xb), aaSub)
			r.cell(row, col, px-col*aaSub, xb-col*aaSub, yb-py, dir)
			return
		}
		ky := ya + floorDiv((k-xa)*(yb-ya), xb-xa)
		col := floorDiv(min(px, k), aaSub)
		r.cell(row, col, px-col*aaSub, k-col*aaSub, ky-py, dir)
		px, py = k, ky
	}
}

// line 加一条边（局部坐标，单位 1/aaSub 物理像素，y 向下）。
func (r *aaRaster) line(x0, y0, x1, y1 int64) {
	if y0 == y1 {
		return
	}
	dir := int64(1)
	if y0 > y1 {
		dir, x0, y0, x1, y1 = -1, x1, y1, x0, y0
	}
	for row := floorDiv(y0, aaSub); row*aaSub < y1; row++ {
		ya, yb := max(y0, row*aaSub), min(y1, row*aaSub+aaSub)
		if ya == yb {
			continue
		}
		xa := x0 + floorDiv((ya-y0)*(x1-x0), y1-y0)
		xb := x0 + floorDiv((yb-y0)*(x1-x0), y1-y0)
		r.rowSegment(int(row), xa, ya-row*aaSub, xb, yb-row*aaSub, dir)
	}
}

// aaRasterize 把字形 g 按字号 size、密度 density 画成 8 位覆盖率的位图。
func (f *ttFont) aaRasterize(g, size, density int) (aaGlyph, error) {
	if size < aaMinSize || density < 1 || density > aaMaxDens || size*density > aaMaxEm {
		return aaGlyph{}, fmt.Errorf("font size %d at density %d is out of range (size at least %d, densities 1..%d, size × density at most %d)", size, density, aaMinSize, aaMaxDens, aaMaxEm)
	}
	cs, err := f.contours(g)
	if err != nil {
		return aaGlyph{}, err
	}
	out := aaGlyph{advance: f.aaAdvance(g, size)}
	em := int64(size * density)
	base := int64(f.aaMetrics(size).baseline*density) * aaSub
	// quadPath 的坐标是字体单位的 2 倍
	tx := func(v int64) int64 { return roundDiv(v*em*aaSub, 2*int64(f.upem)) }
	ty := func(v int64) int64 { return base - roundDiv(v*em*aaSub, 2*int64(f.upem)) }
	type edge struct{ x0, y0, x1, y1 int64 }
	var edges []edge
	for _, c := range cs {
		seq := quadPath(c)
		for i := 0; i+1 < len(seq); {
			a := seq[i]
			ax, ay := tx(a.x), ty(a.y)
			if seq[i+1].on {
				b := seq[i+1]
				edges = append(edges, edge{ax, ay, tx(b.x), ty(b.y)})
				i++
				continue
			}
			c, b := seq[i+1], seq[i+2]
			cx, cy, bx, by := tx(c.x), ty(c.y), tx(b.x), ty(b.y)
			// 均分成 m 段时，弦离曲线最远 |a − 2c + b| / (4m²)；取 m 让它不超过 1/64 像素。
			dev := abs64(ax-2*cx+bx) + abs64(ay-2*cy+by)
			m := int64(1)
			for m < 64 && m*m*aaSub < 16*dev {
				m++
			}
			px, py := ax, ay
			for k := int64(1); k <= m; k++ {
				u, v := m-k, k
				qx := roundDiv(u*u*ax+2*u*v*cx+v*v*bx, m*m)
				qy := roundDiv(u*u*ay+2*u*v*cy+v*v*by, m*m)
				edges = append(edges, edge{px, py, qx, qy})
				px, py = qx, qy
			}
			i += 2
		}
	}
	if len(edges) == 0 {
		return out, nil
	}
	minX, minY, maxX, maxY := edges[0].x0, edges[0].y0, edges[0].x0, edges[0].y0
	for _, e := range edges {
		minX, maxX = min(minX, e.x0, e.x1), max(maxX, e.x0, e.x1)
		minY, maxY = min(minY, e.y0, e.y1), max(maxY, e.y0, e.y1)
	}
	px0, py0 := floorDiv(minX, aaSub), floorDiv(minY, aaSub)
	w := int(floorDiv(maxX+aaSub-1, aaSub) - px0)
	h := int(floorDiv(maxY+aaSub-1, aaSub) - py0)
	r := &aaRaster{w: w, h: h, cover: make([]int64, h*(w+1)), area: make([]int64, h*(w+1))}
	for _, e := range edges {
		r.line(e.x0-px0*aaSub, e.y0-py0*aaSub, e.x1-px0*aaSub, e.y1-py0*aaSub)
	}
	alpha := make([]byte, w*h)
	for y := 0; y < h; y++ {
		var acc int64
		for x := 0; x < w; x++ {
			i := y*(w+1) + x
			v := abs64(2*aaSub*(acc+r.cover[i]) - r.area[i])
			acc += r.cover[i]
			alpha[y*w+x] = byte((min(v, aaFull)*255 + aaFull/2) / aaFull)
		}
	}
	x0, y0, tw, th := trimAlpha(alpha, w, h)
	out.x, out.y, out.w, out.h = int(px0)+x0, int(py0)+y0, tw, th
	for y := y0; y < y0+th; y++ {
		out.alpha = append(out.alpha, alpha[y*w+x0:y*w+x0+tw]...)
	}
	return out, nil
}

// trimAlpha 是位图里不为 0 的像素的外框；全是 0 时宽高为 0。
func trimAlpha(alpha []byte, w, h int) (x0, y0, tw, th int) {
	x0, y0 = w, h
	x1, y1 := -1, -1
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			if alpha[y*w+x] != 0 {
				x0, y0, x1, y1 = min(x0, x), min(y0, y), max(x1, x), max(y1, y)
			}
		}
	}
	if x1 < 0 {
		return 0, 0, 0, 0
	}
	return x0, y0, x1 - x0 + 1, y1 - y0 + 1
}

// aaFont 把字体 f 里 chars 的字形按字号 size、密度 density 画出来，按码位排序；字体里没有的字符不画（运行时画方框）。
func aaFont(f *ttFont, chars []rune, size, density int) (aaMetrics, []aaGlyph, error) {
	cs := append([]rune(nil), chars...)
	sort.Slice(cs, func(i, j int) bool { return cs[i] < cs[j] })
	var codes []rune
	for i, c := range cs {
		if _, ok := f.cmap[c]; ok && (i == 0 || c != cs[i-1]) {
			codes = append(codes, c)
		}
	}
	glyphs := make([]aaGlyph, len(codes))
	errs := make([]error, len(codes))
	parallel(len(codes), func(i int) {
		glyphs[i], errs[i] = f.aaRasterize(f.cmap[codes[i]], size, density)
		glyphs[i].code = codes[i]
	})
	for i, err := range errs {
		if err != nil {
			return aaMetrics{}, nil, fmt.Errorf("%q: %w", codes[i], err)
		}
	}
	return f.aaMetrics(size), glyphs, nil
}

// parallel 在几个协程里对 0..n-1 各调用一次 fn。各次互不相关，结果由 fn 按下标放好，所以和单线程时一样。
func parallel(n int, fn func(i int)) {
	var wg sync.WaitGroup
	next := make(chan int)
	for k := 0; k < runtime.NumCPU(); k++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for i := range next {
				fn(i)
			}
		}()
	}
	for i := 0; i < n; i++ {
		next <- i
	}
	close(next)
	wg.Wait()
}

// 平滑字资源（GWTF，格式见 sdk/include/gw/gwa.h 的 gwa_tfont）。
const (
	tfMagic   = 0x32545747 // "GWT2"（ABI 2.6 起的格式；旧的 "GWTF" 不再用）
	tfHeader  = 32
	tfChar    = 8
	tfGlyph   = 12
	tfOutline = 8
	tfMaxDens = 4
)

// encodeTFont 把字体 f 里 chars 的字形按字号 size 画成 1 倍，编成 GWTF；字体里没有的字符不编。densities 大于 1
// （游戏做了高清）时另外存字形的轮廓，高清模式下系统按本机的倍数现画（gwa.h 的 gwa_tfont_outline）。
// 没有的字符往右走半个字号。
func encodeTFont(f *ttFont, chars []rune, size, densities int) ([]byte, aaMetrics, int, error) {
	if densities < 1 || densities > tfMaxDens {
		return nil, aaMetrics{}, 0, fmt.Errorf("densities must be 1..%d", tfMaxDens)
	}
	m, glyphs, err := aaFont(f, chars, size, 1)
	if err != nil {
		return nil, aaMetrics{}, 0, err
	}
	// 高清模式下最大的倍数按 6 算（docs/sdk-and-abi.md）：字号乘它也要在栅格化的范围里
	if densities > 1 && size*6 > aaMaxEm*2 {
		return nil, aaMetrics{}, 0, fmt.Errorf("font size %d is out of range for HD (at most %d)", size, aaMaxEm*2/6)
	}
	n := len(glyphs)
	if n > 0xFFFF || m.line > 0xFFFF || m.line <= 0 || f.upem > 0xFFFF {
		return nil, aaMetrics{}, 0, fmt.Errorf("the font does not fit the format (%d glyphs, line height %d)", n, m.line)
	}
	out := make([]byte, tfHeader, tfHeader+tfChar*n)
	binary.LittleEndian.PutUint32(out[0:], tfMagic)
	binary.LittleEndian.PutUint16(out[4:], uint16(size))
	binary.LittleEndian.PutUint16(out[6:], uint16(m.line))
	binary.LittleEndian.PutUint16(out[8:], uint16(m.baseline))
	binary.LittleEndian.PutUint16(out[10:], uint16(n))
	binary.LittleEndian.PutUint32(out[12:], uint32(int32(size<<15)))
	for _, g := range glyphs {
		out = binary.LittleEndian.AppendUint32(out, uint32(g.code))
		out = binary.LittleEndian.AppendUint32(out, uint32(g.advance))
	}
	align := func() {
		for len(out)%4 != 0 {
			out = append(out, 0)
		}
	}
	align()
	table := len(out)
	binary.LittleEndian.PutUint32(out[16:], uint32(table))
	out = append(out, make([]byte, tfGlyph*n)...)
	for i, g := range glyphs {
		if g.w > 0xFFFF || g.h > 0xFFFF || g.x < -0x8000 || g.x > 0x7FFF || g.y < -0x8000 || g.y > 0x7FFF {
			return nil, aaMetrics{}, 0, fmt.Errorf("%q does not fit the format", g.code)
		}
		r := out[table+tfGlyph*i:]
		binary.LittleEndian.PutUint32(r[0:], uint32(len(out)-table))
		binary.LittleEndian.PutUint16(r[4:], uint16(g.w))
		binary.LittleEndian.PutUint16(r[6:], uint16(g.h))
		binary.LittleEndian.PutUint16(r[8:], uint16(int16(g.x)))
		binary.LittleEndian.PutUint16(r[10:], uint16(int16(g.y)))
		out = append(out, g.alpha...)
	}
	align()
	if densities > 1 {
		// 轮廓：每个字形一条 gwa_tfont_outline，后面是点；点是 quadPath 的结果（字体单位的 2 倍，隐含的点已插好）
		ot := len(out)
		binary.LittleEndian.PutUint32(out[20:], uint32(ot))
		binary.LittleEndian.PutUint16(out[24:], uint16(f.upem))
		out = append(out, make([]byte, tfOutline*n)...)
		for i, g := range glyphs {
			cs, err := f.contours(f.cmap[g.code])
			if err != nil {
				return nil, aaMetrics{}, 0, fmt.Errorf("%q: %w", g.code, err)
			}
			r := out[ot+tfOutline*i:]
			binary.LittleEndian.PutUint32(r[0:], uint32(len(out)-ot))
			points := 0
			for _, c := range cs {
				for k, p := range quadPath(c) {
					if p.x < -0x8000 || p.x > 0x7FFF || p.y < -0x8000 || p.y > 0x7FFF {
						return nil, aaMetrics{}, 0, fmt.Errorf("%q: the outline is too large for the format", g.code)
					}
					flags := uint16(0)
					if p.on {
						flags |= 1
					}
					if k == 0 {
						flags |= 2
					}
					out = binary.LittleEndian.AppendUint16(out, uint16(int16(p.x)))
					out = binary.LittleEndian.AppendUint16(out, uint16(int16(p.y)))
					out = binary.LittleEndian.AppendUint16(out, flags)
					points++
				}
			}
			if points > 0xFFFF {
				return nil, aaMetrics{}, 0, fmt.Errorf("%q has too many points", g.code)
			}
			binary.LittleEndian.PutUint16(out[ot+tfOutline*i+4:], uint16(points)) // 追加过点，r 可能已经不是 out 的了
		}
		align()
	}
	return out, m, n, nil
}

// compileTTF 编译一个平滑字：data 是 TrueType 字体，按字号 size 画 1 到 densities 倍的字形。
// 只留用到的字符，规则和 NAME.bdf 相同（ASCII、src/ 下字符串常量里的字符、NAME.chars 里的字符）。
func compileTTF(rel, name, dir string, data, chars []byte, size, densities int) (Asset, error) {
	f, err := parseTTF(data)
	if err != nil {
		return Asset{}, &Error{rel, 0, err.Error()}
	}
	keep, all := usedRunes(filepath.Dir(dir), chars)
	var want, missing []rune
	if all {
		for c := range f.cmap {
			want = append(want, c)
		}
	} else {
		for c := range keep {
			if _, ok := f.cmap[c]; ok {
				want = append(want, c)
			} else if c > 126 {
				missing = append(missing, c)
			}
		}
	}
	sort.Slice(missing, func(i, j int) bool { return missing[i] < missing[j] })
	enc, m, n, err := encodeTFont(f, want, size, densities)
	if err != nil {
		return Asset{}, &Error{rel, 0, err.Error()}
	}
	return Asset{Name: name, Type: TypeTFont, Data: enc, Font: &FontInfo{Height: m.line, Baseline: m.baseline, Glyphs: n, Missing: missing}}, nil
}
