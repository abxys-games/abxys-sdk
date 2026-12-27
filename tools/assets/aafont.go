package assets

import (
	"encoding/binary"
	"fmt"
	"path/filepath"
	"runtime"
	"sort"
	"sync"
)

// Smooth text for hd mode: TrueType outlines drawn as glyphs with 8-bit coverage at size × density. Metrics are
// not hinted.
//
// The size is in logical pixels per em (like font-size in CSS), at least 6, and size × density (the physical
// pixels per em) is at most 256. Coordinates in native mode are physical pixels: text is drawn at density 1 and
// the size is in physical pixels too, so a title on a large screen needs a size of 100 or more. The line height
// is ascender − descender + lineGap from hhea and the baseline is ascender below the top of the line, both
// scaled to the size and rounded to whole logical pixels. Reason: AI knows font sizes from CSS, and lines are
// laid out in logical coordinates, so the layout is the same at every density. At density d a glyph is drawn
// with em = size × d physical pixels and its baseline is baseline × d physical pixels below the top of the
// line. The bitmap, and the offsets of its top left corner from the pen and from the top of the line, are in
// physical pixels. The advance is in 16.16 logical pixels and depends only on the size, so measured widths are
// the same at every density.
//
// Rasterizing: a quadratic curve is split evenly into line segments. The number of segments depends on how far
// the curve is from its chord, for an error of at most 1/64 pixel. Each segment adds its signed area to the
// pixels it crosses (each pixel records the height the edge covers, and that height times the horizontal
// position of the edge in the pixel). Coverage is then summed along each row from left to right, its absolute
// value is limited to 1, and the result is scaled to 0–255. Contours that overlap in the same direction are
// limited to full coverage; contours in the opposite direction (holes in a glyph) cancel out. All arithmetic is
// on integers, so the same font file gives byte-identical glyphs on every machine.

const (
	aaSub     = 256               // fixed-point units per physical pixel
	aaFull    = 2 * aaSub * aaSub // accumulated value of a fully covered pixel
	aaMinSize = 6
	aaMaxEm   = 256 // at most this many physical pixels per em
	aaMaxDens = 4
)

// aaMetrics describes a line of one size, in logical pixels.
type aaMetrics struct {
	size, line, baseline int
}

// aaGlyph is one glyph at one density.
type aaGlyph struct {
	code    rune
	advance int32 // advance in 16.16 logical pixels
	w, h    int   // size of the bitmap in physical pixels
	x, y    int   // top left corner of the bitmap relative to the pen and to the top of the line, in physical pixels
	alpha   []byte
}

// roundDiv is a / b rounded to the nearest integer (b > 0).
func roundDiv(a, b int64) int64 { return floorDiv(2*a+b, 2*b) }

func (f *ttFont) aaMetrics(size int) aaMetrics {
	s, u := int64(size), int64(f.upem)
	return aaMetrics{
		size:     size,
		line:     int(roundDiv(s*int64(f.ascent-f.descent+f.lineGap), u)),
		baseline: int(roundDiv(s*int64(f.ascent), u)),
	}
}

// aaAdvance is the advance of glyph g at the given size, in 16.16 logical pixels.
func (f *ttFont) aaAdvance(g, size int) int32 {
	return int32(roundDiv(int64(f.advance[g])*int64(size)<<16, int64(f.upem)))
}

// aaRaster is the accumulation table of one glyph: w+1 cells per row (an edge exactly on the right border falls
// in cell w).
type aaRaster struct {
	w, h        int
	cover, area []int64
}

// cell adds a piece of an edge that stays within one column (coordinates within the row, ya < yb) to the cell
// at row, col. fxa and fxb are the horizontal positions of the two ends within the cell (0..aaSub).
func (r *aaRaster) cell(row int, col int64, fxa, fxb, dy, dir int64) {
	i := row*(r.w+1) + int(col)
	r.cover[i] += dir * dy
	r.area[i] += dir * dy * (fxa + fxb)
}

// rowSegment adds a piece of an edge that lies in one row: from (xa, ya) to (xb, yb), with y relative to the
// row and 0 ≤ ya < yb ≤ aaSub. It is split at column borders.
func (r *aaRaster) rowSegment(row int, xa, ya, xb, yb, dir int64) {
	step := int64(1)
	if xb < xa {
		step = -1
	}
	px, py := xa, ya
	for {
		// The next column border: the first one after px when going right, the first one before px when going
		// left.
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

// line adds an edge (local coordinates in units of 1/aaSub physical pixel, y pointing down).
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

// aaRasterize draws glyph g at the given size and density as a bitmap with 8-bit coverage.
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
	// coordinates from quadPath are 2 × the font units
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
			// Split evenly into m segments, the chord is at most |a − 2c + b| / (4m²) from the curve. Choose m
			// so that this is no more than 1/64 pixel.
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

// trimAlpha returns the bounding box of the pixels that are not 0. If all are 0, its width and height are 0.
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

// aaFont draws the glyphs of chars from font f at the given size and density, sorted by code point. Characters
// that the font does not have are left out (the runtime draws a box for them).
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

// parallel calls fn once for each of 0..n-1 in several goroutines. The calls are independent and fn stores its
// result by index, so the outcome is the same as with a single thread.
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

// Smooth font asset (GWTF, see gwa_tfont in sdk/include/gw/gwa.h for the format).
const (
	tfMagic   = 0x32545747 // "GWT2" (the format since ABI 2.6; the old "GWTF" is no longer used)
	tfHeader  = 32
	tfChar    = 8
	tfGlyph   = 12
	tfOutline = 8
	tfMaxDens = 4
)

// encodeTFont draws the glyphs of chars from font f at the given size and 1x and encodes them as GWTF.
// Characters that the font does not have are left out. If densities is greater than 1 (the game supports hd),
// the glyph outlines are stored too, and in hd mode the system draws them at the scale of the device
// (gwa_tfont_outline in gwa.h). A missing character advances the pen by half the font size.
func encodeTFont(f *ttFont, chars []rune, size, densities int) ([]byte, aaMetrics, int, error) {
	if densities < 1 || densities > tfMaxDens {
		return nil, aaMetrics{}, 0, fmt.Errorf("densities must be 1..%d", tfMaxDens)
	}
	m, glyphs, err := aaFont(f, chars, size, 1)
	if err != nil {
		return nil, aaMetrics{}, 0, err
	}
	// The largest scale in hd mode is taken as 6 (docs/sdk-and-abi.md): the size times 6 must also be in the
	// range of the rasterizer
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
		// Outlines: one gwa_tfont_outline per glyph, followed by the points from quadPath (2 × the font units,
		// with the implied points inserted)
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
			binary.LittleEndian.PutUint16(out[ot+tfOutline*i+4:], uint16(points)) // points have been appended, so r may no longer point into out
		}
		align()
	}
	return out, m, n, nil
}

// compileTTF compiles a smooth font: data is a TrueType font, drawn at the given size and 1x. If densities is
// greater than 1 the glyph outlines are stored too (see encodeTFont).
// Only the characters in use are kept, by the same rules as for NAME.bdf (ASCII, characters in string literals
// under src/, and characters in NAME.chars).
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
