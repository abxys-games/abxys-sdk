package assets

// Bitmap fonts (GWFN, see gwa_font in sdk/include/gw/gwa.h): proportional, looked up by Unicode code point. The
// sources are:
//
//	a font block in *.txt: encoded as GWFN if chars= has non-ASCII characters or proportional is given (otherwise it stays a
//	                  monospaced image font). With proportional, the width of each glyph extends to its rightmost
//	                  stroke, plus letter spacing of spacing=N (default 1); a space is half the cell width.
//	NAME.sdkfont      a font that comes with the SDK. The file holds its name (see sdkFonts below). Glyphs are selected
//	                  as for NAME.bdf, and the text of its license is added to the game package (data asset
//	                  sdk-font-licenses).
//	NAME.bdf          BDF bitmap font (many open source pixel fonts come in this format). Only the glyphs in use are
//	                  kept: ASCII 32–126, the characters in all string literals of the .c and .h files under src/ in the
//	                  project, and the characters listed in NAME.chars (for text put together at run time; a line "all"
//	                  in that file keeps every glyph). Reason: a Chinese font has tens of thousands of characters, too
//	                  many for a game package, while a game often uses only a few hundred.

import (
	"bufio"
	"bytes"
	"compress/gzip"
	"encoding/binary"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"unicode/utf8"

	"github.com/abxys-games/abxys-sdk"
)

// FontGlyph is one glyph. The bitmap has as many rows as the line height of the font, with Width pixels in each
// row.
type FontGlyph struct {
	Code    rune
	Width   int
	Advance int
	Rows    [][]bool
}

// FontInfo holds the line height and glyph count of a font, and the characters that the source code uses but
// the font does not have (reported by gw assets).
type FontInfo struct {
	Height, Glyphs int
	Baseline       int // smooth fonts: pixels from the top of the line to the baseline (logical pixels at 1x); 0 for bitmap fonts, which have none
	Missing        []rune
}

// EncodeFont encodes a GWFN font. glyphs need not be sorted.
func EncodeFont(height, missing int, glyphs []FontGlyph) ([]byte, error) {
	if height < 1 || height > 0xFFFF || missing < 1 || missing > 0xFFFF || len(glyphs) > 0xFFFF {
		return nil, fmt.Errorf("bad font: height %d, missing advance %d, %d glyphs", height, missing, len(glyphs))
	}
	sorted := append([]FontGlyph(nil), glyphs...)
	sort.Slice(sorted, func(i, j int) bool { return sorted[i].Code < sorted[j].Code })
	out := make([]byte, 12, 12+12*len(sorted))
	binary.LittleEndian.PutUint32(out[0:], 0x4E465747) // "GWFN"
	binary.LittleEndian.PutUint16(out[4:], uint16(height))
	binary.LittleEndian.PutUint16(out[6:], uint16(len(sorted)))
	binary.LittleEndian.PutUint16(out[8:], uint16(missing))
	var bitmaps []byte
	for i, g := range sorted {
		if i > 0 && g.Code == sorted[i-1].Code {
			return nil, fmt.Errorf("character %q is in the font twice", g.Code)
		}
		if g.Width < 0 || g.Width > 255 || g.Advance < 0 || g.Advance > 255 {
			return nil, fmt.Errorf("character %q is %d pixels wide and advances %d; both must be 0..255", g.Code, g.Width, g.Advance)
		}
		out = binary.LittleEndian.AppendUint32(out, uint32(g.Code))
		out = binary.LittleEndian.AppendUint32(out, uint32(len(bitmaps)))
		out = append(out, byte(g.Width), byte(g.Advance), 0, 0)
		stride := (g.Width + 7) / 8
		for y := 0; y < height; y++ {
			row := make([]byte, stride)
			for x := 0; x < g.Width; x++ {
				if y < len(g.Rows) && x < len(g.Rows[y]) && g.Rows[y][x] {
					row[x/8] |= 0x80 >> (x % 8)
				}
			}
			bitmaps = append(bitmaps, row...)
		}
	}
	return append(out, bitmaps...), nil
}

// textFontGWFN encodes a font block as GWFN. A monospaced glyph fills its cell; with proportional it is
// narrowed to its rightmost stroke.
func textFontGWFN(b *textBlock, chars []rune) (Asset, error) {
	spacing := 1
	if s, ok := b.args["spacing"]; ok {
		n, err := strconv.Atoi(s)
		if err != nil || n < 0 || n > 16 {
			return Asset{}, &Error{b.file, b.line, fmt.Sprintf("bad spacing=%s (0..16)", s)}
		}
		spacing = n
	}
	_, prop := b.args["proportional"]
	var glyphs []FontGlyph
	for i, c := range chars {
		rows := make([][]bool, b.h)
		right := 0
		for y := 0; y < b.h; y++ {
			r := b.rows[i*b.h+y]
			if len(r.text) != b.w {
				return Asset{}, &Error{b.file, r.line, fmt.Sprintf("row is %d characters wide, font %s is %d", len(r.text), b.name, b.w)}
			}
			rows[y] = make([]bool, b.w)
			for x := 0; x < b.w; x++ {
				if r.text[x] != '.' {
					rows[y][x] = true
					right = max(right, x+1)
				}
			}
		}
		g := FontGlyph{Code: c, Width: b.w, Advance: b.w, Rows: rows}
		if prop {
			g.Width, g.Advance = right, right+spacing
		}
		glyphs = append(glyphs, g)
	}
	space := b.w
	if prop {
		space = max(2, b.w/2)
	}
	if !containsRune(chars, ' ') {
		glyphs = append(glyphs, FontGlyph{Code: ' ', Advance: space})
	}
	data, err := EncodeFont(b.h, b.w, glyphs)
	if err != nil {
		return Asset{}, &Error{b.file, b.line, err.Error()}
	}
	return Asset{Name: b.name, Type: TypeFont, Data: data, Font: &FontInfo{Height: b.h, Glyphs: len(glyphs)}}, nil
}

func containsRune(rs []rune, r rune) bool {
	for _, x := range rs {
		if x == r {
			return true
		}
	}
	return false
}

// usedRunes returns the characters to keep in a BDF font: ASCII 32–126, characters in string literals under
// src/, and characters in NAME.chars. If all is true, every glyph is kept.
func usedRunes(projectDir string, chars []byte) (keep map[rune]bool, all bool) {
	keep = map[rune]bool{}
	for r := rune(32); r <= 126; r++ {
		keep[r] = true
	}
	for _, line := range strings.Split(string(chars), "\n") {
		if strings.TrimSpace(line) == "all" {
			return keep, true
		}
		for _, r := range line {
			if r >= 32 {
				keep[r] = true
			}
		}
	}
	_ = filepath.WalkDir(filepath.Join(projectDir, "src"), func(p string, d os.DirEntry, err error) error {
		if err != nil || d.IsDir() || !(strings.HasSuffix(p, ".c") || strings.HasSuffix(p, ".h")) {
			return nil
		}
		src, err := os.ReadFile(p)
		if err != nil {
			return nil
		}
		for _, m := range stringLiteral.FindAll(src, -1) {
			for _, r := range string(m) {
				if r >= 32 && r != utf8.RuneError {
					keep[r] = true
				}
			}
		}
		return nil
	})
	return keep, false
}

var stringLiteral = regexp.MustCompile(`"(?:[^"\\\n]|\\.)*"`)

// parseBDF reads a BDF font and keeps only the characters in keep (every character if all is set). The line
// height is FONT_ASCENT + FONT_DESCENT (the height of FONTBOUNDINGBOX if they are missing). Each glyph is
// placed on the baseline by its BBX, and its width extends to its rightmost pixel.
func parseBDF(file string, data []byte, keep map[rune]bool, all bool) (height int, glyphs []FontGlyph, err error) {
	sc := bufio.NewScanner(bytes.NewReader(data))
	sc.Buffer(make([]byte, 64*1024), 1024*1024)
	ascent, descent, bbH, bbY := -1, -1, 0, 0
	ln := 0
	bad := func(msg string) error { return &Error{file, ln, msg} }
	type glyph struct {
		code             rune
		dwidth           int
		w, h, xoff, yoff int
		bits             []string
	}
	var cur *glyph
	var raw []glyph
	inBitmap := false
	for sc.Scan() {
		ln++
		f := strings.Fields(sc.Text())
		if len(f) == 0 {
			continue
		}
		atoi := func(i int) int {
			if i >= len(f) {
				err = bad("missing number in " + f[0])
				return 0
			}
			v, e := strconv.Atoi(f[i])
			if e != nil {
				err = bad(fmt.Sprintf("bad number %q in %s", f[i], f[0]))
			}
			return v
		}
		switch {
		case inBitmap && f[0] != "ENDCHAR":
			cur.bits = append(cur.bits, f[0])
		case f[0] == "FONTBOUNDINGBOX":
			bbH, bbY = atoi(2), atoi(4)
		case f[0] == "FONT_ASCENT":
			ascent = atoi(1)
		case f[0] == "FONT_DESCENT":
			descent = atoi(1)
		case f[0] == "STARTCHAR":
			cur = &glyph{code: -1}
		case f[0] == "ENCODING" && cur != nil:
			cur.code = rune(atoi(1))
		case f[0] == "DWIDTH" && cur != nil:
			cur.dwidth = atoi(1)
		case f[0] == "BBX" && cur != nil:
			cur.w, cur.h, cur.xoff, cur.yoff = atoi(1), atoi(2), atoi(3), atoi(4)
		case f[0] == "BITMAP" && cur != nil:
			inBitmap = true
		case f[0] == "ENDCHAR" && cur != nil:
			inBitmap = false
			if cur.code >= 0 && (all || keep[cur.code]) {
				raw = append(raw, *cur)
			}
			cur = nil
		}
		if err != nil {
			return 0, nil, err
		}
	}
	if ascent < 0 || descent < 0 {
		ascent, descent = bbH+bbY, -bbY
	}
	height = ascent + descent
	if height < 1 || height > 255 {
		return 0, nil, &Error{file, 0, fmt.Sprintf("font height %d is not 1..255 (FONT_ASCENT + FONT_DESCENT)", height)}
	}
	for _, g := range raw {
		x0 := max(g.xoff, 0)
		top := ascent - (g.yoff + g.h) // position of the top row of the glyph within the line
		fg := FontGlyph{Code: g.code, Width: 0, Advance: g.dwidth, Rows: make([][]bool, height)}
		for y := range fg.Rows {
			fg.Rows[y] = make([]bool, x0+g.w)
		}
		for r, hex := range g.bits {
			y := top + r
			if r >= g.h || y < 0 || y >= height {
				continue
			}
			for x := 0; x < g.w && x/4 < len(hex); x++ {
				nib, e := strconv.ParseUint(hex[x/4:x/4+1], 16, 8)
				if e != nil {
					return 0, nil, &Error{file, 0, fmt.Sprintf("character %U: bad bitmap row %q", g.code, hex)}
				}
				if nib&(8>>(x%4)) != 0 {
					fg.Rows[y][x0+x] = true
					fg.Width = max(fg.Width, x0+x+1)
				}
			}
		}
		glyphs = append(glyphs, fg)
	}
	return height, glyphs, nil
}

// compileBDF compiles NAME.bdf. dir is the assets/ directory (the project directory is its parent), and chars
// is the content of NAME.chars (may be empty).
func compileBDF(rel, name, dir string, data, chars []byte) (Asset, error) {
	keep, all := usedRunes(filepath.Dir(dir), chars)
	height, glyphs, err := parseBDF(rel, data, keep, all)
	if err != nil {
		return Asset{}, err
	}
	have := map[rune]bool{}
	for _, g := range glyphs {
		have[g.Code] = true
	}
	var missing []rune
	for r := range keep {
		if !have[r] && r > 126 {
			missing = append(missing, r)
		}
	}
	sort.Slice(missing, func(i, j int) bool { return missing[i] < missing[j] })
	enc, err := EncodeFont(height, max(2, height/2), glyphs)
	if err != nil {
		return Asset{}, &Error{rel, 0, err.Error()}
	}
	return Asset{Name: name, Type: TypeFont, Data: enc, Font: &FontInfo{Height: height, Glyphs: len(glyphs), Missing: missing}}, nil
}

// sdkFont is a font that comes with the SDK: a bitmap font as BDF (gzip, unchanged from upstream) or a smooth
// font as TrueType (gzip), plus the text of the licenses that must be distributed with it.
type sdkFont struct {
	bdf      string
	ttf      string
	licenses []string
}

// read returns the uncompressed BDF.
func (f sdkFont) read() ([]byte, error) { return readGzip(f.bdf) }

// readGzip uncompresses a gzip file that comes with the SDK.
func readGzip(path string) ([]byte, error) {
	gz, err := gwgo.SDKFonts.ReadFile(path)
	if err != nil {
		return nil, err
	}
	zr, err := gzip.NewReader(bytes.NewReader(gz))
	if err != nil {
		return nil, err
	}
	return io.ReadAll(zr)
}

const notoSansSCFile = "third_party/noto-sans-sc/NotoSansSC-Medium-ui.ttf.gz"

// sdkFonts lists the names that can be used in NAME.sdkfont.
var sdkFonts = map[string]sdkFont{
	// Fusion Pixel Font, 12 pixels, proportional, Simplified Chinese glyphs: line height 16, with all common
	// Chinese characters. OFL 1.1.
	"fusion-pixel-12": {bdf: "third_party/fusion-pixel-font/fusion-pixel-12px-proportional-zh_hans.bdf.gz",
		licenses: []string{"third_party/fusion-pixel-font/OFL.txt", "third_party/fusion-pixel-font/LICENSES/ark-pixel/OFL.txt",
			"third_party/fusion-pixel-font/LICENSES/cubic-11/OFL.txt", "third_party/fusion-pixel-font/LICENSES/galmuri/LICENSE.txt"}},
	// Smooth font: Noto Sans SC Medium (Google's version of Source Han Sans) with the characters of ASCII,
	// Latin-1 and GB2312 (the same file as the system UI, see uifont.go). Written as the name plus a size:
	// noto-sans-sc 16. OFL 1.1.
	"noto-sans-sc": {ttf: notoSansSCFile, licenses: []string{"third_party/noto-sans-sc/OFL.txt"}},
}

// SDKFontLicenseAsset is the license text added to game packages that use an SDK font (a data asset; the game
// does not need to read it). Reason: the SIL OFL requires the copyright notice and license with every copy of
// the font, including subsets.
const SDKFontLicenseAsset = "sdk-font-licenses"

// compileSDKFont compiles NAME.sdkfont. The file holds the name of an SDK font, followed by the size for a
// smooth font (logical pixels per em).
// Glyphs are selected as for NAME.bdf. licenses collects the license files that must be included.
func compileSDKFont(rel, name, dir string, data, chars []byte, licenses map[string]bool, densities int) (Asset, error) {
	fields := strings.Fields(string(data))
	id := ""
	if len(fields) > 0 {
		id = fields[0]
	}
	f, ok := sdkFonts[id]
	if !ok {
		var names []string
		for n := range sdkFonts {
			names = append(names, n)
		}
		sort.Strings(names)
		return Asset{}, &Error{rel, 1, fmt.Sprintf("unknown SDK font %q (available: %s)", id, strings.Join(names, " "))}
	}
	if f.ttf != "" {
		size := 0
		if len(fields) == 2 {
			size, _ = strconv.Atoi(fields[1])
		}
		if size <= 0 {
			return Asset{}, &Error{rel, 1, fmt.Sprintf("write the font size after the name, e.g. \"%s 16\" (pixels per em at density 1)", id)}
		}
		ttf, err := readGzip(f.ttf)
		if err != nil {
			return Asset{}, &Error{rel, 1, "cannot read the SDK font: " + err.Error()}
		}
		for _, l := range f.licenses {
			licenses[l] = true
		}
		return compileTTF(rel, name, dir, ttf, chars, size, densities)
	}
	if len(fields) != 1 {
		return Asset{}, &Error{rel, 1, fmt.Sprintf("%q is a pixel font with a fixed size; write only its name", id)}
	}
	bdf, err := f.read()
	if err != nil {
		return Asset{}, &Error{rel, 1, "cannot read the SDK font: " + err.Error()}
	}
	for _, l := range f.licenses {
		licenses[l] = true
	}
	return compileBDF(f.bdf, name, dir, bdf, chars)
}

// sdkFontLicenses joins the license texts to include into one data asset.
func sdkFontLicenses(licenses map[string]bool) (Asset, error) {
	var names []string
	for n := range licenses {
		names = append(names, n)
	}
	sort.Strings(names)
	var b bytes.Buffer
	b.WriteString("Fonts in this game package come from the gwgo SDK. Their licenses follow.\n")
	for _, n := range names {
		text, err := gwgo.SDKFonts.ReadFile(n)
		if err != nil {
			return Asset{}, err
		}
		fmt.Fprintf(&b, "\n==== %s ====\n\n", strings.TrimPrefix(n, "third_party/"))
		b.Write(text)
	}
	return Asset{Name: SDKFontLicenseAsset, Type: TypeData, Data: b.Bytes()}, nil
}
