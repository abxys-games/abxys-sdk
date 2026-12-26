package assets

import (
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"sort"
)

// Tier 是游戏的档位（sdk/include/gw/gw_common.h 的 GW_TIER_*），决定图像自带调色板的颜色格式。
type Tier int

const (
	Classic Tier = 0 // 经典档：颜色按 RGB565 存，每个 2 字节
	Modern  Tier = 1 // 现代档：颜色按 0x00RRGGBB 存，每个 4 字节
)

// RGB 是颜色 0x00RRGGBB，与 gw.h 的 GW_RGB 一致。
func RGB(r, g, b uint8) uint32 {
	return uint32(r)<<16 | uint32(g)<<8 | uint32(b)
}

// RGB565 把颜色截成 RGB565（每个分量取高位）。
func RGB565(c uint32) uint16 {
	return uint16(c>>8&0xF800 | c>>5&0x07E0 | c>>3&0x001F)
}

// Expand565 把 RGB565 展开成 0x00RRGGBB：高位复制到低位，与设备显示时一致。
func Expand565(v uint16) uint32 {
	r, g, b := uint32(v>>11), uint32(v>>5&63), uint32(v&31)
	return (r<<3|r>>2)<<16 | (g<<2|g>>4)<<8 | (b<<3 | b>>2)
}

// quantize 把颜色变成这个档位能显示的样子：经典档截成 RGB565 再展开，现代档不变。
func (t Tier) quantize(c uint32) uint32 {
	if t == Classic {
		return Expand565(RGB565(c))
	}
	return c
}

// 默认调色板里有名字的 15 种颜色（索引 1–15），与 sdk/src/core/gw_render.c、gw.h 一致。
var namedColors = [15]struct {
	char    byte
	r, g, b uint8
}{
	{'k', 0x00, 0x00, 0x00}, {'d', 0x55, 0x55, 0x60}, {'l', 0xAA, 0xAA, 0xB4}, {'w', 0xFF, 0xFF, 0xFF},
	{'r', 0xE8, 0x38, 0x38}, {'o', 0xF8, 0x90, 0x30}, {'y', 0xF8, 0xE0, 0x48}, {'g', 0x48, 0xC8, 0x48},
	{'e', 0x20, 0x78, 0x40}, {'c', 0x48, 0xD0, 0xE8}, {'b', 0x30, 0x60, 0xE0}, {'n', 0x18, 0x28, 0x78},
	{'p', 0x90, 0x48, 0xC8}, {'m', 0xF0, 0x70, 0xB8}, {'t', 0xA0, 0x68, 0x30},
}

// DefaultPalette 返回默认调色板的 8 位颜色：0 透明，1–15 有名字，16–231 是 6×6×6 立方体，232–255 是灰阶。
func DefaultPalette() [256]color.NRGBA {
	var p [256]color.NRGBA
	for i, c := range namedColors {
		p[1+i] = color.NRGBA{c.r, c.g, c.b, 0xFF}
	}
	for i := range 216 {
		p[16+i] = color.NRGBA{uint8(i / 36 * 51), uint8(i / 6 % 6 * 51), uint8(i % 6 * 51), 0xFF}
	}
	for i := range 24 {
		v := uint8(8 + i*10)
		p[232+i] = color.NRGBA{v, v, v, 0xFF}
	}
	return p
}

// defaultChars 是文本像素图里默认调色板的字符：'.' 透明，字母对应有名字的颜色。
func defaultChars() map[byte]byte {
	m := map[byte]byte{'.': 0}
	for i, c := range namedColors {
		m[c.char] = byte(1 + i)
	}
	return m
}

// Palette 编码 GWPL 调色板：颜色（0x00RRGGBB，每个 4 字节）对应索引 first 起的连续条目。
func Palette(first int, colors []uint32) ([]byte, error) {
	if first < 0 || first+len(colors) > 256 || len(colors) == 0 {
		return nil, fmt.Errorf("palette with %d colors starting at %d does not fit in 256 entries", len(colors), first)
	}
	out := []byte{'G', 'W', 'P', 'L', byte(first), byte(first >> 8), byte(len(colors)), byte(len(colors) >> 8)}
	for _, c := range colors {
		out = binary.LittleEndian.AppendUint32(out, c)
	}
	return out, nil
}

// ownPalette 把图像编成自带调色板的索引图：alpha 小于 128 的像素透明（索引 0），其余按档位取色（quantize），
// 颜色按数值从小到大排在索引 1 起。不超过 255 种颜色时与原图相同；超过时用中位切分减到 255 种，
// 每个像素取所在那一组的平均色。只用整数运算，结果只取决于像素。
func ownPalette(img image.Image, tier Tier) (pixels []byte, colors []uint32) {
	b := img.Bounds()
	count := map[uint32]int{}
	raw := make([]int64, 0, b.Dx()*b.Dy()) // 0x00RRGGBB，透明是 -1
	for y := b.Min.Y; y < b.Max.Y; y++ {
		for x := b.Min.X; x < b.Max.X; x++ {
			c := color.NRGBAModel.Convert(img.At(x, y)).(color.NRGBA)
			if c.A < 128 {
				raw = append(raw, -1)
				continue
			}
			v := tier.quantize(RGB(c.R, c.G, c.B))
			raw = append(raw, int64(v))
			count[v]++
		}
	}
	all := make([]uint32, 0, len(count))
	for v := range count {
		all = append(all, v)
	}
	sort.Slice(all, func(i, j int) bool { return all[i] < all[j] })
	index := map[uint32]byte{}
	if len(all) <= 255 {
		colors = all
		for i, v := range all {
			index[v] = byte(1 + i)
		}
	} else {
		for _, box := range medianCut(all, count, 255) {
			var r, g, bl, n int
			for _, v := range box {
				k := count[v]
				r += int(v>>16) * k
				g += int(v>>8&255) * k
				bl += int(v&255) * k
				n += k
			}
			colors = append(colors, tier.quantize(RGB(uint8((r+n/2)/n), uint8((g+n/2)/n), uint8((bl+n/2)/n))))
			for _, v := range box {
				index[v] = byte(len(colors))
			}
		}
	}
	if len(colors) == 0 {
		colors = []uint32{0} // 整张透明的图也要有一种颜色
	}
	pixels = make([]byte, len(raw))
	for i, v := range raw {
		if v >= 0 {
			pixels[i] = index[uint32(v)]
		}
	}
	return pixels, colors
}

// medianCut 把颜色分成 n 组：每次取像素最多的一组，沿它跨度最大的分量、在像素数的中位处切开。
func medianCut(all []uint32, count map[uint32]int, n int) [][]uint32 {
	comp := func(v uint32, c int) int { return int(v >> (16 - 8*c) & 255) }
	boxes := [][]uint32{append([]uint32(nil), all...)}
	for len(boxes) < n {
		// 选能再切的（至少两种颜色）、像素最多的一组；平局取靠前的。
		best, bestN := -1, -1
		for i, box := range boxes {
			if len(box) < 2 {
				continue
			}
			total := 0
			for _, v := range box {
				total += count[v]
			}
			if total > bestN {
				best, bestN = i, total
			}
		}
		if best < 0 {
			break
		}
		box := boxes[best]
		axis, span := 0, -1
		for c := 0; c < 3; c++ {
			lo, hi := 1<<30, -1
			for _, v := range box {
				lo, hi = min(lo, comp(v, c)), max(hi, comp(v, c))
			}
			if hi-lo > span {
				axis, span = c, hi-lo
			}
		}
		sort.Slice(box, func(i, j int) bool {
			if a, b := comp(box[i], axis), comp(box[j], axis); a != b {
				return a < b
			}
			return box[i] < box[j]
		})
		half, cut := 0, 1
		for i, v := range box[:len(box)-1] {
			half += count[v]
			cut = i + 1
			if half*2 >= bestN {
				break
			}
		}
		boxes[best] = box[:cut]
		boxes = append(boxes, box[cut:])
	}
	return boxes
}
