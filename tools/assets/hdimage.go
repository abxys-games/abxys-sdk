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

// 高清图像（docs/sdk-and-abi.md 的“高清按倍数画”，格式见 sdk/include/gw/gwa.h 的 GWA_IMAGE_RGBA_MAGIC）：
//
//	NAME@2x.png、NAME@3x.png       按 2 倍、3 倍密度画的图，逻辑大小是像素数除以密度；同一个 NAME 可以给几种密度
//	NAME@WxH@2x.png                按 W×H（逻辑像素）切成多帧
//
// 现代档编成 GWIA：真彩色加 8 位 alpha，从 1 倍到给出的最高密度各一份；没给的密度从比它高的那一份按面积加权缩小，
// 不往大放。经典档（兼容 G&W 的游戏给 G&W 的那一份）只编 1 倍，编成自带调色板的 GWIP，和普通 PNG 一样。
// 原因：同一张图在不同密度的屏上都按物理像素原样画，不用运行时缩放；G&W 上不变。

// densitySuffix 是文件名（去掉 .png）末尾的密度。
var densitySuffix = regexp.MustCompile(`@([234])x$`)

// hdSource 是一张高清 PNG：密度和解码后的像素（直通 alpha）。
type hdSource struct {
	rel     string
	density int
	img     *image.NRGBA
}

// hdName 拆开 PNG 文件名（去掉 .png）：资源名和密度；不是高清图像时 density 为 0。
func hdName(n string) (name string, density int) {
	m := densitySuffix.FindStringSubmatch(n)
	if m == nil {
		return n, 0
	}
	d, _ := strconv.Atoi(m[1])
	return strings.TrimSuffix(n, m[0]), d
}

// nativeName 拆开 PNG 文件名（去掉 .png）：原生模式的图像是 NAME@native（1 倍）或 NAME@native@2x 这样带密度的，
// 返回 NAME（可以带 @WxH）和密度；ok 为 false 表示不是原生模式的图像。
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

// nativeImage 编译原生模式的图像：和高清图像一样（见 compileHD），1 倍是 480 行原生画布的像素，资源名后面加 @native；
// 经典档（G&W）用不到，放空的占位，两个资源段的句柄编号不变。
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

// compileHD 把同一个资源名（name 里可以带 @WxH）的几种密度编成一个资源。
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
	// 从 1 倍到最高密度，每种密度用给出的那张，没给的从比它高的里最接近的一张缩小。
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
		for !provided(srcs, from) { // top 一定是给出的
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

// downsample 把密度 from 的整张图缩成密度 to（to < from）：每个新像素按它盖住的旧像素的面积加权，颜色按 alpha 加权
// （透明的像素不把颜色带进来），四舍五入。逻辑大小是整数，所以一帧的边界不会有新像素跨过去。全部整数运算。
func downsample(src *image.NRGBA, from, to int) *image.NRGBA {
	sw, sh := src.Rect.Dx(), src.Rect.Dy()
	dw, dh := sw/from*to, sh/from*to
	out := image.NewNRGBA(image.Rect(0, 0, dw, dh))
	// 公共网格：一个逻辑像素 from×to 格；旧像素 i 占 [i·to, (i+1)·to)，新像素 j 占 [j·from, (j+1)·from)。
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

// framesRGBA 把整张图按 fw×fh（物理像素）切成帧（从左到右、从上到下），每个像素是 0xAARRGGBB，全透明的是 0。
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

// paletteImage 把一张图编成自带调色板的 GWIP（alpha 小于 128 的像素透明），按 fw×fh 切成帧。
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

// ImageRGBA 编码高清图像（GWIA，gwa.h）：文件头里是一帧的逻辑大小，然后是各密度的目录和像素。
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
	for i, d := range densities {
		out = append(out, byte(d), 0, 0, 0)
		out = binary.LittleEndian.AppendUint32(out, uint32(off))
		out = binary.LittleEndian.AppendUint32(out, uint32(len(blobs[i])))
		off += len(blobs[i])
	}
	for _, b := range blobs {
		out = append(out, b...)
	}
	return out
}

// ParseImageRGBA 解析高清图像（GWIA）：一帧的逻辑大小、帧数、有哪几种密度，以及 1 倍那一份按自带调色板编成的样子
// （alpha 小于 128 的透明，给总览图用；pixels、palette 的含义同 ParseImage）。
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
		if d < 1 || off+size > len(data) || size != w*d*h*d*frames*4 {
			return 0, 0, 0, nil, nil, nil, fmt.Errorf("bad HD image variant %d", i)
		}
		densities = append(densities, d)
		if d == 1 {
			one = data[off : off+size]
		}
	}
	if one == nil {
		return 0, 0, 0, nil, nil, nil, fmt.Errorf("HD image has no 1x variant")
	}
	// 1 倍那一份：帧竖着排成一张图，编成自带调色板的样子
	sheet := image.NewNRGBA(image.Rect(0, 0, w, h*frames))
	for i := 0; i < w*h*frames; i++ {
		v := binary.LittleEndian.Uint32(one[4*i:])
		sheet.SetNRGBA(i%w, i/w, color.NRGBA{uint8(v >> 16), uint8(v >> 8), uint8(v), uint8(v >> 24)})
	}
	px, colors := ownPalette(sheet, Modern)
	palette = append([]uint32{0}, colors...)
	return w, h, frames, densities, px, palette, nil
}
