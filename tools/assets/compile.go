package assets

import (
	"bytes"
	"fmt"
	"image/png"
	"io/fs"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

// CompileDir compiles all assets under dir, including subdirectories, according to the file type:
//
//	*.txt           text pixel art: palettes, sprites, fonts and maps (see text.go; for proportional and Unicode fonts
//	                see font.go)
//	NAME.bdf        BDF bitmap font, only the glyphs in use are kept (see font.go); NAME.chars lists more characters to
//	                keep
//	NAME.sdkfont    a font that comes with the SDK (the file holds the name of the font, plus a size for smooth fonts,
//	                see font.go); the text of its license is added to the package
//	NAME@SIZE.ttf   smooth font: a TrueType font drawn at size SIZE as glyphs with 8-bit coverage (see aafont.go);
//	                glyphs are selected as for NAME.bdf
//	NAME@native.sdkfont, NAME@native@SIZE.ttf  smooth font for native mode: the size is for the 480-line native canvas;
//	                outlines are stored as for hd and drawn at the scale of the device; the asset section of the classic
//	                profile holds an empty placeholder, so handle numbers stay the same
//	NAME.png        PNG with its own palette, shown in its original colors (truncated to RGB565 in the classic profile;
//	                reduced when there are more than 255 colors); pixels with alpha below 128 are transparent.
//	                NAME@WxH.png is cut into frames of W×H (left to right, top to bottom)
//	NAME@2x.png     hd image, true color with 8-bit alpha (see hdimage.go); also NAME@3x.png; NAME@WxH@2x.png is cut
//	                into frames
//	NAME@native.png  image for native mode (see nativeName): an hd image drawn for the 480-line native canvas;
//	                NAME@native@2x.png is the version at 2x and NAME@WxH@native.png is cut into frames; the asset
//	                section of the classic profile holds an empty placeholder
//	NAME.sfx.json   sound effect parameters (see synth.go)
//	NAME.mml        music (see mml.go)
//	NAME.wav        WAV sound effect; NAME.music.wav is music
//	other files     stored unchanged as data assets; the name keeps the extension
//
// The asset name is the path relative to dir (separated by /) without the suffixes above, at most 23 bytes. If
// dir does not exist, the list is empty.
// tier is the profile of the game; it determines how the palettes of PNG images are stored (see
// sdk/include/gw/gwa.h).
// The output depends only on the file contents, the relative paths and the profile, and is byte-identical on
// every platform.
func CompileDir(dir string, tier Tier) ([]Asset, error) { return CompileDirDensities(dir, tier, 1) }

// CompileDirDensities is like CompileDir. If densities is greater than 1 (3 for modern games that support hd),
// it also stores the glyph outlines of smooth fonts, which are drawn at the scale of the device in hd mode.
func CompileDirDensities(dir string, tier Tier, densities int) ([]Asset, error) {
	if _, err := os.Stat(dir); os.IsNotExist(err) {
		return nil, nil
	}
	var files []string
	err := filepath.WalkDir(dir, func(p string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if !d.IsDir() && !strings.HasPrefix(d.Name(), ".") {
			rel, _ := filepath.Rel(dir, p)
			files = append(files, filepath.ToSlash(rel))
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	sort.Strings(files)
	var out []Asset
	var blocks []*textBlock
	licenses := map[string]bool{}  // license files that must go with the SDK fonts in use
	hd := map[string][]hdSource{}  // hd images: asset name (may include @WxH) → the densities (see hdimage.go)
	nat := map[string][]hdSource{} // native images: asset name (may include @WxH, without @native) → the densities
	for _, rel := range files {
		data, err := os.ReadFile(filepath.Join(dir, filepath.FromSlash(rel)))
		if err != nil {
			return nil, err
		}
		if strings.HasSuffix(rel, ".png") {
			if n, d, ok := nativeName(strings.TrimSuffix(rel, ".png")); ok {
				img, err := decodeNRGBA(rel, data)
				if err != nil {
					return nil, err
				}
				nat[n] = append(nat[n], hdSource{rel: rel, density: d, img: img})
				continue
			}
			if n, d := hdName(strings.TrimSuffix(rel, ".png")); d > 0 {
				img, err := decodeNRGBA(rel, data)
				if err != nil {
					return nil, err
				}
				hd[n] = append(hd[n], hdSource{rel: rel, density: d, img: img})
				continue
			}
		}
		a, err := compileFile(dir, rel, data, &blocks, licenses, tier, densities)
		if err != nil {
			return nil, err
		}
		out = append(out, a...)
	}
	names := make([]string, 0, len(hd))
	for n := range hd {
		names = append(names, n)
	}
	sort.Strings(names)
	for _, n := range names {
		a, err := compileHD(n, hd[n], tier)
		if err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	names = names[:0]
	for n := range nat {
		names = append(names, n)
	}
	sort.Strings(names)
	for _, n := range names {
		a, err := nativeImage(n, nat[n], tier)
		if err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	if len(licenses) > 0 {
		l, err := sdkFontLicenses(licenses)
		if err != nil {
			return nil, err
		}
		out = append(out, l)
	}
	text, err := compileText(blocks)
	if err != nil {
		return nil, err
	}
	out = append(out, text...)
	if err := applyMeta(out, blocks); err != nil {
		return nil, err
	}
	seen := map[string]bool{}
	for _, a := range out {
		if seen[a.Name] {
			return nil, &Error{dir, 0, fmt.Sprintf("two assets are named %q", a.Name)}
		}
		if len(a.Name) >= nameLen {
			return nil, &Error{dir, 0, fmt.Sprintf("asset name %q is longer than %d bytes", a.Name, nameLen-1)}
		}
		seen[a.Name] = true
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Name < out[j].Name })
	return out, nil
}

var frameSuffix = regexp.MustCompile(`@(\d+)x(\d+)$`)

func compileFile(assetDir, rel string, data []byte, blocks *[]*textBlock, licenses map[string]bool, tier Tier, densities int) ([]Asset, error) {
	dir, base := path.Split(rel)
	name := func(suffix string) string { return dir + strings.TrimSuffix(base, suffix) }
	// Only images and smooth fonts can be for native mode. @native on any other asset would not restrict it to
	// native mode, so report an error rather than let the author believe it works.
	for _, ext := range []string{".txt", ".bdf", ".sfx.json", ".mml", ".wav"} {
		if strings.HasSuffix(base, ext) && IsNative(name(ext)) {
			return nil, &Error{rel, 0, "only images (.png) and smooth fonts (.sdkfont, NAME@SIZE.ttf) can be for the native screen; drop the " + NativeSuffix}
		}
	}
	switch {
	case strings.HasSuffix(base, ".txt"):
		b, err := parseText(rel, data)
		if err != nil {
			return nil, err
		}
		*blocks = append(*blocks, b...)
		return nil, nil
	case strings.HasSuffix(base, ".png"):
		n := name(".png")
		img, err := png.Decode(bytes.NewReader(data))
		if err != nil {
			return nil, &Error{rel, 0, "cannot decode PNG: " + err.Error()}
		}
		b := img.Bounds()
		fw, fh := b.Dx(), b.Dy()
		if m := frameSuffix.FindStringSubmatch(n); m != nil {
			fw, _ = strconv.Atoi(m[1])
			fh, _ = strconv.Atoi(m[2])
			n = strings.TrimSuffix(n, m[0])
			if fw < 1 || fh < 1 || b.Dx()%fw != 0 || b.Dy()%fh != 0 {
				return nil, &Error{rel, 0, fmt.Sprintf("image is %dx%d, not a whole number of %dx%d frames", b.Dx(), b.Dy(), fw, fh)}
			}
		}
		// All frames of the image share one palette of its own. Then cut it into frames (left to right, top to
		// bottom).
		all, colors := ownPalette(img, tier)
		var px []byte
		frames := 0
		for y := 0; y < b.Dy(); y += fh {
			for x := 0; x < b.Dx(); x += fw {
				for row := 0; row < fh; row++ {
					px = append(px, all[(y+row)*b.Dx()+x:(y+row)*b.Dx()+x+fw]...)
				}
				frames++
			}
		}
		enc, err := ImageOwnPalette(fw, fh, frames, px, colors, tier)
		if err != nil {
			return nil, &Error{rel, 0, err.Error()}
		}
		return []Asset{{Name: n, Type: TypeImage, Data: enc, Image: &ImageInfo{W: fw, H: fh, Frames: frames}}}, nil
	case strings.HasSuffix(base, ".sfx.json"):
		s, err := compileSFX(rel, data)
		if err != nil {
			return nil, err
		}
		return []Asset{{Name: name(".sfx.json"), Type: TypeSound, Data: EncodeSound(s, SoundSFX)}}, nil
	case strings.HasSuffix(base, ".mml"):
		s, loop, note, err := compileMML(rel, data)
		if err != nil {
			return nil, err
		}
		return []Asset{{Name: name(".mml"), Type: TypeSound, Data: EncodeSoundLoop(s, SoundMusic, loop), Note: note}}, nil
	case strings.HasSuffix(base, ".chars"):
		return nil, nil // characters to keep in a BDF font, read by NAME.bdf
	case strings.HasSuffix(base, ".sdkfont"):
		n := name(".sdkfont")
		if IsNative(n) && tier != Modern { /* for native mode: the classic profile (G&W) does not use it, so store an empty placeholder */
			if f, ok := sdkFonts[strings.Fields(string(data) + " ")[0]]; ok { /* list the licenses anyway: the assets of the two sections match one to one */
				for _, l := range f.licenses {
					licenses[l] = true
				}
			}
			return []Asset{{Name: n, Type: TypeData, Native: true}}, nil
		}
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileSDKFont(rel, n, assetDir, data, chars, licenses, densities)
		if err != nil {
			return nil, err
		}
		a.Native = IsNative(n)
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".ttf"):
		n := name(".ttf")
		at := strings.LastIndexByte(n, '@')
		size, err := strconv.Atoi(n[at+1:])
		if at < 0 || err != nil || size <= 0 {
			return nil, &Error{rel, 0, "write the font size in the file name, e.g. NAME@16.ttf (pixels per em at density 1)"}
		}
		n = n[:at]
		if IsNative(n) && tier != Modern { /* for native mode: an empty placeholder in the classic profile (as for .sdkfont) */
			return []Asset{{Name: n, Type: TypeData, Native: true}}, nil
		}
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileTTF(rel, n, assetDir, data, chars, size, densities)
		if err != nil {
			return nil, err
		}
		a.Native = IsNative(n)
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".bdf"):
		n := name(".bdf")
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileBDF(rel, n, assetDir, data, chars)
		if err != nil {
			return nil, err
		}
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".wav"):
		s, err := parseWAV(rel, data)
		if err != nil {
			return nil, err
		}
		kind, n := uint16(SoundSFX), name(".wav")
		if strings.HasSuffix(n, ".music") {
			kind, n = SoundMusic, strings.TrimSuffix(n, ".music")
		}
		return []Asset{{Name: n, Type: TypeSound, Data: EncodeSound(s, kind)}}, nil
	default:
		return []Asset{{Name: rel, Type: TypeData, Data: data}}, nil
	}
}
