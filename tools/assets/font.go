package assets

// 点阵字体（GWFN，见 sdk/include/gw/gwa.h 的 gwa_font）：变宽、按 Unicode 码位查找。两种来源：
//
//	*.txt 的 font 块：chars= 里有非 ASCII 的字符，或者写了 proportional 时编成 GWFN（否则仍是等宽的图像字体）。
//	                  proportional 时每个字形的宽度按它最右边的笔画算，再加 spacing=N（默认 1）的字距；空格宽一半。
//	NAME.sdkfont     随 SDK 提供的字体，文件内容是它的名字（见下面的 sdkFonts），裁剪规则与 NAME.bdf 相同；
//	                  游戏包里另外附上它的许可证原文（数据资源 sdk-font-licenses）。
//	NAME.bdf         BDF 点阵字体（很多开源的像素字体有这种格式）。只留下用到的字形：ASCII 32–126、
//	                  项目 src/ 下 .c 和 .h 文件里所有字符串常量中的字符，以及 NAME.chars 文件里列出的字符
//	                  （运行时拼出来的文字要用到的字；文件里有一行 all 时保留全部字形）。原因：中文字体有几万个字，
//	                  全部放进游戏包太大，而一个游戏用到的往往只有几百个。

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

// FontGlyph 是一个字形：位图有字体的行高那么多行，每行 Width 个像素。
type FontGlyph struct {
	Code    rune
	Width   int
	Advance int
	Rows    [][]bool
}

// FontInfo 是字体的行高、字形数，以及源码里用到、字体里却没有的字符（gw assets 报告）。
type FontInfo struct {
	Height, Glyphs int
	Baseline       int // 平滑字：行顶到基线的像素数（字号 1 倍的逻辑像素）；点阵字没有，为 0
	Missing        []rune
}

// EncodeFont 编码 GWFN 字体；glyphs 不必排好序。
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

// textFontGWFN 把 font 块编成 GWFN：等宽时每个字形整格；proportional 时按最右边的笔画收窄。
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

// usedRunes 是 BDF 字体要保留的字符：ASCII 32–126、src/ 下字符串常量里的字符、NAME.chars 里的字符。all 为真时全部保留。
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

// parseBDF 读 BDF 字体，只留 keep 里的字符（all 时全部）。行高是 FONT_ASCENT + FONT_DESCENT
// （没有时用 FONTBOUNDINGBOX 的高）；每个字形按它的 BBX 放到基线上，宽度到最右边的像素为止。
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
		top := ascent - (g.yoff + g.h) // 字形最上面一行在行里的位置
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

// compileBDF 编译 NAME.bdf：dir 是 assets/ 目录（项目目录是它的上一级），chars 是 NAME.chars 的内容（可以为空）。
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

// sdkFont 是随 SDK 提供的一套字体：点阵字体是 BDF（gzip 压缩，原样取自上游），平滑字是 TrueType（gzip 压缩），
// 加上必须随字体分发的许可证原文。
type sdkFont struct {
	bdf      string
	ttf      string
	licenses []string
}

// read 解压出 BDF 原文。
func (f sdkFont) read() ([]byte, error) { return readGzip(f.bdf) }

// readGzip 解压 SDK 自带的一个 gzip 文件。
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

// sdkFonts 列出 NAME.sdkfont 里可以写的名字。
var sdkFonts = map[string]sdkFont{
	// 缝合像素字体（Fusion Pixel Font）12 像素、比例宽度、简体中文字形：行高 16，常用汉字齐全。OFL 1.1。
	"fusion-pixel-12": {bdf: "third_party/fusion-pixel-font/fusion-pixel-12px-proportional-zh_hans.bdf.gz",
		licenses: []string{"third_party/fusion-pixel-font/OFL.txt", "third_party/fusion-pixel-font/LICENSES/ark-pixel/OFL.txt",
			"third_party/fusion-pixel-font/LICENSES/cubic-11/OFL.txt", "third_party/fusion-pixel-font/LICENSES/galmuri/LICENSE.txt"}},
	// 平滑字：思源黑体的 Google 版本 Noto Sans SC Medium，ASCII、Latin-1 和 GB2312 的字符（和系统界面同一份，见 uifont.go）。
	// 写法是名字加字号：noto-sans-sc 16。OFL 1.1。
	"noto-sans-sc": {ttf: notoSansSCFile, licenses: []string{"third_party/noto-sans-sc/OFL.txt"}},
}

// SDKFontLicenseAsset 是用了 SDK 字体的游戏包里附带的许可证原文（数据资源，游戏不用读它）。
// 原因：SIL OFL 要求随字体（包括裁剪后的字体）的每一份副本附上版权声明和许可证。
const SDKFontLicenseAsset = "sdk-font-licenses"

// compileSDKFont 编译 NAME.sdkfont：内容是 SDK 字体的名字，平滑字后面再写字号（每 em 的逻辑像素）。
// 裁剪规则与 NAME.bdf 相同；licenses 收集要附带的许可证文件。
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

// sdkFontLicenses 把要附带的许可证原文接成一个数据资源。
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
