package assets

import (
	"encoding/binary"
	"fmt"
	"sort"
)

// TrueType fonts: only static fonts with glyf outlines (quadratic curves, including composite glyphs) are
// supported, not CFF outlines (.otf), font collections (.ttc) or variable fonts. Used for the smooth text of
// the system UI (uifont.go) and for smooth text in hd mode (aafont.go). All arithmetic is on integers, so the
// same font file gives byte-identical glyphs on every machine (the reference images depend on this).

type ttFont struct {
	tables   map[string][]byte
	upem     int
	ascent   int // ascender, descender and lineGap from hhea (font units, descender is negative)
	descent  int
	lineGap  int
	glyphs   int
	locaLong bool
	cmap     map[rune]int
	advance  []int // advance of each glyph (font units)
}

type ttPoint struct {
	x, y int32
	on   bool
}

func be16(b []byte, o int) int  { return int(binary.BigEndian.Uint16(b[o:])) }
func bes16(b []byte, o int) int { return int(int16(binary.BigEndian.Uint16(b[o:]))) }
func be32(b []byte, o int) int  { return int(binary.BigEndian.Uint32(b[o:])) }

func parseTTF(data []byte) (f *ttFont, err error) {
	defer func() {
		if r := recover(); r != nil { // out of range: the file is truncated or malformed
			f, err = nil, fmt.Errorf("malformed TrueType font: %v", r)
		}
	}()
	switch v := be32(data, 0); v {
	case 0x00010000, 0x74727565: // 'true' is used by Apple
	case 0x4F54544F: // 'OTTO'
		return nil, fmt.Errorf("the font has CFF outlines (OpenType .otf), which are not supported; use a TrueType font with glyf outlines (.ttf)")
	case 0x74746366: // 'ttcf'
		return nil, fmt.Errorf("font collections (.ttc) are not supported; use a single .ttf font")
	default:
		return nil, fmt.Errorf("not a TrueType font (version %#x)", v)
	}
	f = &ttFont{tables: map[string][]byte{}, cmap: map[rune]int{}}
	for i := 0; i < be16(data, 4); i++ {
		r := data[12+16*i:]
		off, n := be32(r, 8), be32(r, 12)
		f.tables[string(r[:4])] = data[off : off+n]
	}
	for _, t := range []string{"head", "hhea", "maxp", "hmtx", "loca", "glyf", "cmap"} {
		if f.tables[t] == nil {
			return nil, fmt.Errorf("the font has no %s table", t)
		}
	}
	if f.tables["fvar"] != nil {
		return nil, fmt.Errorf("variable fonts are not supported; use a static instance")
	}
	head, hhea := f.tables["head"], f.tables["hhea"]
	f.upem = be16(head, 18)
	f.locaLong = bes16(head, 50) == 1
	f.ascent, f.descent, f.lineGap = bes16(hhea, 4), bes16(hhea, 6), bes16(hhea, 8)
	f.glyphs = be16(f.tables["maxp"], 4)
	hm := be16(hhea, 34)
	hmtx := f.tables["hmtx"]
	f.advance = make([]int, f.glyphs)
	for g := 0; g < f.glyphs; g++ {
		f.advance[g] = be16(hmtx, 4*min(g, hm-1))
	}
	if err := f.parseCmap(); err != nil {
		return nil, err
	}
	return f, nil
}

// parseCmap reads a Unicode mapping: preferably format 12 (all code points), otherwise format 4 (Basic
// Multilingual Plane).
func (f *ttFont) parseCmap() error {
	cm := f.tables["cmap"]
	var sub4, sub12 []byte
	for i := 0; i < be16(cm, 2); i++ {
		p, e, off := be16(cm, 4+8*i), be16(cm, 6+8*i), be32(cm, 8+8*i)
		if p != 0 && !(p == 3 && (e == 1 || e == 10)) {
			continue
		}
		switch be16(cm, off) {
		case 12:
			sub12 = cm[off:]
		case 4:
			sub4 = cm[off:]
		}
	}
	switch {
	case sub12 != nil:
		for i := 0; i < be32(sub12, 12); i++ {
			g := sub12[16+12*i:]
			for c := be32(g, 0); c <= be32(g, 4); c++ {
				f.cmap[rune(c)] = be32(g, 8) + c - be32(g, 0)
			}
		}
	case sub4 != nil:
		seg := be16(sub4, 6) / 2
		ends, starts, deltas, ranges := 14, 16+2*seg, 16+4*seg, 16+6*seg
		for i := 0; i < seg; i++ {
			start, end := be16(sub4, starts+2*i), be16(sub4, ends+2*i)
			delta, ro := be16(sub4, deltas+2*i), be16(sub4, ranges+2*i)
			for c := start; c <= end && c != 0xFFFF; c++ {
				g := (c + delta) & 0xFFFF
				if ro != 0 {
					g = be16(sub4, ranges+2*i+ro+2*(c-start))
					if g != 0 {
						g = (g + delta) & 0xFFFF
					}
				}
				if g != 0 {
					f.cmap[rune(c)] = g
				}
			}
		}
	default:
		return fmt.Errorf("the font has no Unicode cmap (format 4 or 12)")
	}
	return nil
}

// glyph is the data of glyph g in the glyf table (nil for an empty glyph).
func (f *ttFont) glyph(g int) []byte {
	loca := f.tables["loca"]
	var a, b int
	if f.locaLong {
		a, b = be32(loca, 4*g), be32(loca, 4*g+4)
	} else {
		a, b = 2*be16(loca, 2*g), 2*be16(loca, 2*g+2)
	}
	if a >= b {
		return nil
	}
	return f.tables["glyf"][a:b]
}

// contours returns the contours of glyph g (font units, y pointing up). A composite glyph is expanded into the
// transformed contours of its components.
func (f *ttFont) contours(g int) (out [][]ttPoint, err error) {
	defer func() {
		if r := recover(); r != nil {
			out, err = nil, fmt.Errorf("glyph %d is malformed: %v", g, r)
		}
	}()
	return f.outline(g, 0)
}

// Component flags of composite glyphs
const (
	ttArgWords       = 0x0001
	ttArgsXY         = 0x0002
	ttScale          = 0x0008
	ttMoreComponents = 0x0020
	ttXYScale        = 0x0040
	ttTwoByTwo       = 0x0080
	ttScaledOffset   = 0x0800
	ttUnscaledOffset = 0x1000
)

func (f *ttFont) outline(g, depth int) ([][]ttPoint, error) {
	if g >= f.glyphs {
		return nil, fmt.Errorf("glyph %d does not exist", g)
	}
	d := f.glyph(g)
	if d == nil {
		return nil, nil
	}
	if bes16(d, 0) < 0 {
		return f.composite(g, d, depth)
	}
	return simpleOutline(d), nil
}

// composite expands a composite glyph: each component is transformed by a 2×2 matrix (F2Dot14) and then moved.
// The offset is either a pair of coordinates or "align point b of the component with existing point a". There
// is no hinting, and ROUND_XY_TO_GRID is ignored. Results are rounded to font units.
func (f *ttFont) composite(g int, d []byte, depth int) ([][]ttPoint, error) {
	if depth >= 8 {
		return nil, fmt.Errorf("glyph %d: composite glyphs are nested too deeply", g)
	}
	var out [][]ttPoint
	p := 10
	for {
		flags, gi := be16(d, p), be16(d, p+2)
		p += 4
		var a1, a2 int
		switch {
		case flags&ttArgWords != 0 && flags&ttArgsXY != 0:
			a1, a2 = bes16(d, p), bes16(d, p+2)
			p += 4
		case flags&ttArgWords != 0:
			a1, a2 = be16(d, p), be16(d, p+2)
			p += 4
		case flags&ttArgsXY != 0:
			a1, a2 = int(int8(d[p])), int(int8(d[p+1]))
			p += 2
		default:
			a1, a2 = int(d[p]), int(d[p+1])
			p += 2
		}
		// x' = a·x + c·y, y' = b·x + d·y (the glyf table in OpenType)
		a, b, c, dd := 1<<14, 0, 0, 1<<14
		switch {
		case flags&ttScale != 0:
			a = bes16(d, p)
			dd = a
			p += 2
		case flags&ttXYScale != 0:
			a, dd = bes16(d, p), bes16(d, p+2)
			p += 4
		case flags&ttTwoByTwo != 0:
			a, b, c, dd = bes16(d, p), bes16(d, p+2), bes16(d, p+4), bes16(d, p+6)
			p += 8
		}
		f2 := func(v int64) int32 { return int32(floorDiv(v+1<<13, 1<<14)) }
		tf := func(x, y int32) (int32, int32) {
			return f2(int64(a)*int64(x) + int64(c)*int64(y)), f2(int64(b)*int64(x) + int64(dd)*int64(y))
		}
		sub, err := f.outline(gi, depth+1)
		if err != nil {
			return nil, err
		}
		for _, cs := range sub {
			for i := range cs {
				cs[i].x, cs[i].y = tf(cs[i].x, cs[i].y)
			}
		}
		var dx, dy int32
		if flags&ttArgsXY != 0 {
			dx, dy = int32(a1), int32(a2)
			if flags&ttScaledOffset != 0 && flags&ttUnscaledOffset == 0 {
				dx, dy = tf(dx, dy)
			}
		} else {
			pa, ok1 := nthPoint(out, a1)
			pb, ok2 := nthPoint(sub, a2)
			if !ok1 || !ok2 {
				return nil, fmt.Errorf("glyph %d: a component is anchored to point %d or %d, which does not exist", g, a1, a2)
			}
			dx, dy = pa.x-pb.x, pa.y-pb.y
		}
		for _, cs := range sub {
			for i := range cs {
				cs[i].x += dx
				cs[i].y += dy
			}
			out = append(out, cs)
		}
		if flags&ttMoreComponents == 0 {
			return out, nil
		}
	}
}

// ttPathPoint is a point from quadPath. Its coordinates are 2 × the font units; if on is false it is the
// control point of a quadratic curve.
type ttPathPoint struct {
	x, y int64
	on   bool
}

// quadPath writes a contour as a closed list of points that starts at a point on the curve and ends at the same
// point. The implied midpoint is inserted between two adjacent control points, so there is a point on the curve
// on both sides of every control point. Coordinates are multiplied by 2, so an implied midpoint is never half a
// unit. A contour with fewer than 2 points is empty.
func quadPath(c []ttPoint) []ttPathPoint {
	n := len(c)
	if n < 2 {
		return nil
	}
	start := 0
	for start < n && !c[start].on {
		start++
	}
	var first ttPathPoint
	if start == n { // all control points: start at the midpoint of the first and the last
		first = ttPathPoint{int64(c[0].x) + int64(c[n-1].x), int64(c[0].y) + int64(c[n-1].y), true}
		start = 0
	} else {
		first = ttPathPoint{2 * int64(c[start].x), 2 * int64(c[start].y), true}
		start++
	}
	seq := []ttPathPoint{first}
	for k := 0; k < n; k++ {
		q := c[(start+k)%n]
		p := ttPathPoint{2 * int64(q.x), 2 * int64(q.y), q.on}
		if last := seq[len(seq)-1]; !q.on && !last.on {
			seq = append(seq, ttPathPoint{(last.x + p.x) / 2, (last.y + p.y) / 2, true})
		}
		seq = append(seq, p)
	}
	if last := seq[len(seq)-1]; !last.on || last.x != first.x || last.y != first.y {
		seq = append(seq, first)
	}
	return seq
}

// nthPoint is point n of the outline, counted in order.
func nthPoint(cs [][]ttPoint, n int) (ttPoint, bool) {
	for _, c := range cs {
		if n < len(c) {
			return c[n], true
		}
		n -= len(c)
	}
	return ttPoint{}, false
}

// simpleOutline parses the outline of a simple glyph.
func simpleOutline(d []byte) (out [][]ttPoint) {
	n := bes16(d, 0)
	ends := make([]int, n)
	for i := range ends {
		ends[i] = be16(d, 10+2*i)
	}
	points := 0
	if n > 0 {
		points = ends[n-1] + 1
	}
	p := 10 + 2*n
	p += 2 + be16(d, p) // skip the instructions
	flags := make([]byte, 0, points)
	for len(flags) < points {
		fl := d[p]
		p++
		flags = append(flags, fl)
		if fl&8 != 0 { // repeat
			for k := int(d[p]); k > 0; k-- {
				flags = append(flags, fl)
			}
			p++
		}
	}
	pts := make([]ttPoint, points)
	for axis := 0; axis < 2; axis++ {
		short, same := byte(2), byte(0x10)
		if axis == 1 {
			short, same = 4, 0x20
		}
		v := int32(0)
		for i, fl := range flags {
			switch {
			case fl&short != 0:
				dv := int32(d[p])
				p++
				if fl&same == 0 {
					dv = -dv
				}
				v += dv
			case fl&same == 0:
				v += int32(int16(binary.BigEndian.Uint16(d[p:])))
				p += 2
			}
			if axis == 0 {
				pts[i].x = v
			} else {
				pts[i].y = v
			}
			pts[i].on = fl&1 != 0
		}
	}
	start := 0
	for _, e := range ends {
		if e >= start {
			out = append(out, pts[start:e+1])
		}
		start = e + 1
	}
	return out
}

// subsetTTF writes a TrueType font with only chars: .notdef plus the glyph of each character (sorted by code
// point; characters that are missing are skipped). It keeps the copyright and license (the name table). It
// writes only the tables needed for rendering, and cmap is format 12.
func subsetTTF(f *ttFont, chars []rune) ([]byte, error) {
	cs := append([]rune(nil), chars...)
	sort.Slice(cs, func(i, j int) bool { return cs[i] < cs[j] })
	var keep []rune
	gids := []int{0}
	for i, c := range cs {
		if g, ok := f.cmap[c]; ok && (i == 0 || c != cs[i-1]) {
			if d := f.glyph(g); d != nil && bes16(d, 0) < 0 {
				return nil, fmt.Errorf("%q is a composite glyph, which is not supported", c)
			}
			keep = append(keep, c)
			gids = append(gids, g)
		}
	}
	var glyf, loca, hmtx []byte
	for _, g := range gids {
		loca = binary.BigEndian.AppendUint32(loca, uint32(len(glyf)))
		glyf = append(glyf, f.glyph(g)...)
		for len(glyf)%4 != 0 {
			glyf = append(glyf, 0)
		}
		lsb := 0
		if d := f.glyph(g); d != nil {
			lsb = bes16(d, 2)
		}
		hmtx = binary.BigEndian.AppendUint16(hmtx, uint16(f.advance[g]))
		hmtx = binary.BigEndian.AppendUint16(hmtx, uint16(int16(lsb)))
	}
	loca = binary.BigEndian.AppendUint32(loca, uint32(len(glyf)))
	// cmap: one format 12 subtable (Windows, all Unicode code points). Consecutive code points with consecutive
	// glyph numbers form one group.
	var groups []byte
	ng := 0
	for i := 0; i < len(keep); {
		j := i
		for j+1 < len(keep) && keep[j+1] == keep[j]+1 {
			j++
		}
		groups = binary.BigEndian.AppendUint32(groups, uint32(keep[i]))
		groups = binary.BigEndian.AppendUint32(groups, uint32(keep[j]))
		groups = binary.BigEndian.AppendUint32(groups, uint32(i+1))
		ng++
		i = j + 1
	}
	cmap := []byte{0, 0, 0, 1, 0, 3, 0, 10, 0, 0, 0, 12, 0, 12, 0, 0}
	cmap = binary.BigEndian.AppendUint32(cmap, uint32(16+len(groups)))
	cmap = binary.BigEndian.AppendUint32(cmap, 0)
	cmap = binary.BigEndian.AppendUint32(cmap, uint32(ng))
	cmap = append(cmap, groups...)

	head := append([]byte(nil), f.tables["head"]...)
	binary.BigEndian.PutUint32(head[8:], 0) // checkSumAdjustment is computed last
	binary.BigEndian.PutUint16(head[50:], 1)
	hhea := append([]byte(nil), f.tables["hhea"]...)
	binary.BigEndian.PutUint16(hhea[34:], uint16(len(gids)))
	maxp := append([]byte(nil), f.tables["maxp"]...)
	binary.BigEndian.PutUint16(maxp[4:], uint16(len(gids)))
	tables := map[string][]byte{"head": head, "hhea": hhea, "maxp": maxp, "hmtx": hmtx, "loca": loca, "glyf": glyf, "cmap": cmap}
	if post := f.tables["post"]; len(post) >= 32 {
		p := append([]byte(nil), post[:32]...)
		binary.BigEndian.PutUint32(p, 0x00030000) // no glyph names
		tables["post"] = p
	}
	for _, t := range []string{"name", "OS/2", "cvt ", "fpgm", "prep", "gasp"} {
		if f.tables[t] != nil {
			tables[t] = f.tables[t]
		}
	}
	return writeSFNT(tables), nil
}

func ttChecksum(b []byte) uint32 {
	var s uint32
	for i := 0; i < len(b); i += 4 {
		var w [4]byte
		copy(w[:], b[i:])
		s += binary.BigEndian.Uint32(w[:])
	}
	return s
}

// writeSFNT writes the tables, sorted by tag, to a font file and fills in the checksums.
func writeSFNT(tables map[string][]byte) []byte {
	var tags []string
	for t := range tables {
		tags = append(tags, t)
	}
	sort.Strings(tags)
	n := len(tags)
	sel := 0
	for 1<<(sel+1) <= n {
		sel++
	}
	out := binary.BigEndian.AppendUint32(nil, 0x00010000)
	out = binary.BigEndian.AppendUint16(out, uint16(n))
	out = binary.BigEndian.AppendUint16(out, uint16(16<<sel))
	out = binary.BigEndian.AppendUint16(out, uint16(sel))
	out = binary.BigEndian.AppendUint16(out, uint16(16*n-16<<sel))
	off := 12 + 16*n
	var body []byte
	headAt := 0
	for _, t := range tags {
		d := tables[t]
		if t == "head" {
			headAt = off + len(body)
		}
		out = append(out, t...)
		out = binary.BigEndian.AppendUint32(out, ttChecksum(d))
		out = binary.BigEndian.AppendUint32(out, uint32(off+len(body)))
		out = binary.BigEndian.AppendUint32(out, uint32(len(d)))
		body = append(body, d...)
		for len(body)%4 != 0 {
			body = append(body, 0)
		}
	}
	out = append(out, body...)
	binary.BigEndian.PutUint32(out[headAt+8:], 0xB1B0AFBA-ttChecksum(out))
	return out
}
