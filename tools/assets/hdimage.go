package assets

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

// hd images (docs/sdk-and-abi.md; see GWA_IMAGE_RGBA_MAGIC in sdk/include/gw/gwa.h for the format):
//
//	NAME@2x.png, @3x, @4x  drawn at 2x, 3x or 4x density; the logical size is the size in pixels divided
//	                       by the density. One NAME can come in several densities
//	NAME@WxH@2x.png        cut into frames of W×H (logical pixels)
//
// In the modern profile they are encoded as GWIA: true color with 8-bit alpha, one copy for each density from
// 1x to the highest one given. A missing density is reduced from the next higher one given, weighted by area;
// images are never enlarged. In the classic profile (the G&W version of a game compatible with G&W) only 1x is
// encoded, as GWIP with its own palette, like an ordinary PNG. Reason: on screens of different densities the
// same image is drawn in physical pixels as it is, without scaling at run time, and nothing changes on the G&W.

// densitySuffix is the density at the end of a file name (without .png).
var densitySuffix = regexp.MustCompile(`@([234])x$`)

// hdSource is one hd PNG: its density and the decoded pixels (straight alpha).
type hdSource struct {
	rel     string
	density int
	img     *image.NRGBA
}

// hdName splits a PNG file name (without .png) into the asset name and the density. density is 0 if it is not
// an hd image.
func hdName(n string) (name string, density int) {
	m := densitySuffix.FindStringSubmatch(n)
	if m == nil {
		return n, 0
	}
	d, _ := strconv.Atoi(m[1])
	return strings.TrimSuffix(n, m[0]), d
}

// nativeName splits a PNG file name (without .png). An image for native mode is called NAME@native (1x), or has
// a density as in NAME@native@2x. It returns NAME (may include @WxH) and the density; ok is false if this is
// not an image for native mode.
func nativeName(stem string) (name string, density int, ok bool) {
	n, d := hdName(stem)
	if d == 0 {
		d = 1
	}
	if !IsNative(n) {
		return stem, 0, false
	}
	return strings.TrimSuffix(n, NativeSuffix), d, true
}

// nativeImage compiles an image for native mode, in the same way as an hd image (see compileHD). 1x is in
// pixels of the 480-line native canvas, and @native is added to the asset name. The classic profile (G&W) does
// not use it and gets an empty placeholder, so handle numbers are the same in both asset sections.
func nativeImage(n string, srcs []hdSource, tier Tier) (Asset, error) {
	if tier != Modern {
		return Asset{Name: strings.TrimSuffix(n, frameSuffix.FindString(n)) + NativeSuffix, Type: TypeData, Native: true}, nil
	}
	a, err := compileHD(n, srcs, tier)
	if err != nil {
		return Asset{}, err
	}
	a.Name += NativeSuffix
	a.Native = true
	return a, nil
}

func decodeNRGBA(rel string, data []byte) (*image.NRGBA, error) {
	img, err := png.Decode(bytes.NewReader(data))
	if err != nil {
		return nil, &Error{rel, 0, "cannot decode PNG: " + err.Error()}
	}
	b := img.Bounds()
	out := image.NewNRGBA(image.Rect(0, 0, b.Dx(), b.Dy()))
	for y := 0; y < b.Dy(); y++ {
		for x := 0; x < b.Dx(); x++ {
			out.SetNRGBA(x, y, color.NRGBAModel.Convert(img.At(b.Min.X+x, b.Min.Y+y)).(color.NRGBA))
		}
	}
	return out, nil
}

// compileHD encodes the densities of one asset name (name may include @WxH) as one asset.
func compileHD(name string, srcs []hdSource, tier Tier) (Asset, error) {
	sort.Slice(srcs, func(i, j int) bool { return srcs[i].density < srcs[j].density })
	first := srcs[0]
	lw, lh := first.img.Rect.Dx()/first.density, first.img.Rect.Dy()/first.density
	for _, s := range srcs {
		w, h := s.img.Rect.Dx(), s.img.Rect.Dy()
		if w%s.density != 0 || h%s.density != 0 {
			return Asset{}, &Error{s.rel, 0, fmt.Sprintf("image is %dx%d, not a whole number of %dx pixels", w, h, s.density)}
		}
		if w/s.density != lw || h/s.density != lh {
			return Asset{}, &Error{s.rel, 0, fmt.Sprintf("is %dx%d logical pixels, but %s is %dx%d", w/s.density, h/s.density, first.rel, lw, lh)}
		}
	}
	fw, fh := lw, lh
	if m := frameSuffix.FindStringSubmatch(name); m != nil {
		fw, _ = strconv.Atoi(m[1])
		fh, _ = strconv.Atoi(m[2])
		name = strings.TrimSuffix(name, m[0])
		if fw < 1 || fh < 1 || lw%fw != 0 || lh%fh != 0 {
			return Asset{}, &Error{first.rel, 0, fmt.Sprintf("image is %dx%d logical pixels, not a whole number of %dx%d frames", lw, lh, fw, fh)}
		}
	}
	frames := (lw / fw) * (lh / fh)
	// For each density from 1x to the highest, use the image given for it, or reduce the closest one above it.
	top := srcs[len(srcs)-1].density
	sheets := map[int]*image.NRGBA{}
	for _, s := range srcs {
		sheets[s.density] = s.img
	}
	for d := top - 1; d >= 1; d-- {
		if sheets[d] != nil {
			continue
		}
		from := d + 1
		for !provided(srcs, from) { // top is always given
			from++
		}
		sheets[d] = downsample(sheets[from], from, d)
	}
	info := &ImageInfo{W: fw, H: fh, Frames: frames}
	if tier != Modern {
		data, err := paletteImage(sheets[1], fw, fh, tier)
		if err != nil {
			return Asset{}, &Error{first.rel, 0, err.Error()}
		}
		return Asset{Name: name, Type: TypeImage, Data: data, Image: info}, nil
	}
	var densities []int
	var blobs [][]byte
	for d := 1; d <= top; d++ {
		densities = append(densities, d)
		blobs = append(blobs, framesRGBA(sheets[d], fw*d, fh*d))
	}
	return Asset{Name: name, Type: TypeImage, Data: ImageRGBA(fw, fh, frames, densities, blobs), Image: info}, nil
}

func provided(srcs []hdSource, d int) bool {
	for _, s := range srcs {
		if s.density == d {
			return true
		}
	}
	return false
}

// downsample reduces a whole image from density from to density to (to < from). Each new pixel is the average
// of the old pixels it covers, weighted by area, with colors also weighted by alpha (so transparent pixels add
// no color), and rounded. The logical size is a whole number, so no new pixel crosses the border of a frame.
// All arithmetic is on integers.
func downsample(src *image.NRGBA, from, to int) *image.NRGBA {
	sw, sh := src.Rect.Dx(), src.Rect.Dy()
	dw, dh := sw/from*to, sh/from*to
	out := image.NewNRGBA(image.Rect(0, 0, dw, dh))
	// Common grid: a logical pixel is from×to cells wide; old pixel i covers [i·to, (i+1)·to), new pixel j
	// covers [j·from, (j+1)·from).
	span := func(j int) (lo, hi int) { return j * from / to, ((j+1)*from + to - 1) / to }
	weight := func(i, j int) int64 {
		lo, hi := max(i*to, j*from), min((i+1)*to, (j+1)*from)
		return int64(max(hi-lo, 0))
	}
	total := int64(from * from)
	for y := 0; y < dh; y++ {
		y0, y1 := span(y)
		for x := 0; x < dw; x++ {
			x0, x1 := span(x)
			var a, r, g, b int64
			for sy := y0; sy < y1 && sy < sh; sy++ {
				wy := weight(sy, y)
				for sx := x0; sx < x1 && sx < sw; sx++ {
					w := wy * weight(sx, x)
					c := src.NRGBAAt(sx, sy)
					wa := w * int64(c.A)
					a += wa
					r += wa * int64(c.R)
					g += wa * int64(c.G)
					b += wa * int64(c.B)
				}
			}
			if a == 0 {
				continue
			}
			out.SetNRGBA(x, y, color.NRGBA{R: uint8((r + a/2) / a), G: uint8((g + a/2) / a), B: uint8((b + a/2) / a),
				A: uint8((a + total/2) / total)})
		}
	}
	return out
}

// framesRGBA cuts a whole image into frames of fw×fh physical pixels (left to right, top to bottom). Each pixel
// is 0xAARRGGBB, and fully transparent ones are 0.
func framesRGBA(sheet *image.NRGBA, fw, fh int) []byte {
	b := sheet.Rect
	var out []byte
	for y := 0; y < b.Dy(); y += fh {
		for x := 0; x < b.Dx(); x += fw {
			for row := 0; row < fh; row++ {
				for col := 0; col < fw; col++ {
					c := sheet.NRGBAAt(x+col, y+row)
					v := uint32(c.A)<<24 | uint32(c.R)<<16 | uint32(c.G)<<8 | uint32(c.B)
					if c.A == 0 {
						v = 0
					}
					out = binary.LittleEndian.AppendUint32(out, v)
				}
			}
		}
	}
	return out
}

// paletteImage encodes an image as GWIP with its own palette (pixels with alpha below 128 are transparent), cut
// into frames of fw×fh.
func paletteImage(img image.Image, fw, fh int, tier Tier) ([]byte, error) {
	b := img.Bounds()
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
	return ImageOwnPalette(fw, fh, frames, px, colors, tier)
}

// ImageRGBA encodes an HD image (GWIA, see gwa.h): the header has the logical size of one frame, then come the directory of
// densities and the pixels, compressed when that makes them smaller (see hdpack.go).
func ImageRGBA(w, h, frames int, densities []int, blobs [][]byte) []byte {
	head := 12 + 4 + 12*len(densities)
	out := make([]byte, 0, head)
	out = binary.LittleEndian.AppendUint32(out, 0x41495747) // "GWIA"
	out = binary.LittleEndian.AppendUint16(out, uint16(w))
	out = binary.LittleEndian.AppendUint16(out, uint16(h))
	out = binary.LittleEndian.AppendUint16(out, uint16(frames))
	out = binary.LittleEndian.AppendUint16(out, 0)
	out = append(out, byte(len(densities)), 0, 0, 0)
	off := head
	stored := make([][]byte, len(blobs))
	for i, d := range densities {
		var encoding byte
		encoding, stored[i] = packPixelsOnce(blobs[i], w*d)
		out = append(out, byte(d), encoding, 0, 0)
		out = binary.LittleEndian.AppendUint32(out, uint32(off))
		out = binary.LittleEndian.AppendUint32(out, uint32(len(stored[i])))
		off += len(stored[i])
	}
	for _, b := range stored {
		out = append(out, b...)
	}
	return out
}

// ParseImageRGBA parses an hd image (GWIA). It returns the logical size of a frame, the number of frames, the
// densities it has, and the 1x copy converted to an image with its own palette (alpha below 128 is transparent;
// used by the overview sheet). pixels and palette mean the same as in ParseImage.
func ParseImageRGBA(data []byte) (w, h, frames int, densities []int, pixels []byte, palette []uint32, err error) {
	if len(data) < 16 || binary.LittleEndian.Uint32(data) != 0x41495747 {
		return 0, 0, 0, nil, nil, nil, fmt.Errorf("not an HD image")
	}
	w, h, frames = int(binary.LittleEndian.Uint16(data[4:])), int(binary.LittleEndian.Uint16(data[6:])), int(binary.LittleEndian.Uint16(data[8:]))
	n := int(data[12])
	if n < 1 || len(data) < 16+12*n {
		return 0, 0, 0, nil, nil, nil, fmt.Errorf("bad HD image directory")
	}
	var one []byte
	for i := 0; i < n; i++ {
		e := data[16+12*i:]
		d, off, size := int(e[0]), int(binary.LittleEndian.Uint32(e[4:])), int(binary.LittleEndian.Uint32(e[8:]))
		if d < 1 || off+size > len(data) {
			return 0, 0, 0, nil, nil, nil, fmt.Errorf("bad HD image variant %d", i)
		}
		px, err := unpackPixels(e[1], data[off:off+size], w*d, w*d*h*d*frames*4)
		if err != nil {
			return 0, 0, 0, nil, nil, nil, fmt.Errorf("HD image variant %d: %w", i, err)
		}
		densities = append(densities, d)
		if d == 1 {
			one = px
		}
	}
	if one == nil {
		return 0, 0, 0, nil, nil, nil, fmt.Errorf("HD image has no 1x variant")
	}
	// The 1x copy: stack the frames into one image and convert it to an image with its own palette
	sheet := image.NewNRGBA(image.Rect(0, 0, w, h*frames))
	for i := 0; i < w*h*frames; i++ {
		v := binary.LittleEndian.Uint32(one[4*i:])
		sheet.SetNRGBA(i%w, i/w, color.NRGBA{uint8(v >> 16), uint8(v >> 8), uint8(v), uint8(v >> 24)})
	}
	px, colors := ownPalette(sheet, Modern)
	palette = append([]uint32{0}, colors...)
	return w, h, frames, densities, px, palette, nil
}
