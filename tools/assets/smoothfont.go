package assets

import (
	"encoding/binary"
	"fmt"
	"sort"
)

// Smooth text (GWSF): each glyph is a bitmap with 16 gray levels, and the system UI blends the text color into
// the picture by gray level (firmware/apps/ui.c). Glyphs are drawn from TrueType outlines at build time: each
// pixel has 8×8 sample points, the nonzero winding rule tells which are inside the outline, and the coverage is
// scaled to 0–15. All arithmetic is on integers.
//
// Format (little-endian):
//
//	header, 16 bytes: magic "GWSF", line height (pixels), number of glyphs, advance of a missing character,
//	        distance from the top of the line to the baseline, 4 bytes reserved
//	glyph table: 16 bytes each, in ascending code point order: code point u32, bitmap offset u32 (from the start of the
//	        bitmaps), width u8, height u8, distance from the pen to the left of the bitmap i8, distance from the top of the
//	        line to the top of the bitmap i8, advance u8, 3 bytes reserved
//	bitmaps: (width + 1) / 2 bytes per row, with the left pixel in the high 4 bits
const (
	sfMagic    = 0x46535747 // "GWSF"
	sfSamples  = 8          // samples per pixel in each direction
	sfSub      = 256        // fixed-point precision within a sample
	sfHeader   = 16
	sfGlyphRec = 16
)

type sfGlyph struct {
	code    rune
	w, h    int
	x, y    int
	advance int
	alpha   []byte // w*h values of 0–15
}

// sfSize is a font size: the line height is line pixels, the size of the text is ppem (pixels per em), and the
// baseline is baseline pixels below the top of the line.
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

// rasterize draws glyph g as a grayscale bitmap. Coordinates: x goes right from the pen, y goes down from the
// top of the line, in units of 1/(sfSamples*sfSub) pixel.
func (f *ttFont) rasterize(g int, s sfSize) (sfGlyph, error) {
	cs, err := f.contours(g)
	if err != nil {
		return sfGlyph{}, err
	}
	unit := int64(sfSamples * sfSub)
	// Outline points are first multiplied by 2 (so implied midpoints are never half a unit) and then converted
	// to fixed-point pixels.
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
			// Split a quadratic curve into m segments: the longer its control polygon, the more segments.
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
	// Find the sample rows each edge falls on (rows with their center yc in [ya, yb)) and store the crossings
	// by row.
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
			// Samples with their center in [xs[k].x, xs[k+1].x)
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

// trim removes the rows and columns around the glyph that are all 0.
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

// encodeSmoothFont encodes the glyphs of chars from font f at size s as GWSF. Characters that the font does not
// have are left out (the UI draws a box for them).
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
	missing := (f.upem*s.ppem*2 + f.upem) / (2 * f.upem) // the box is one full-width character wide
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
