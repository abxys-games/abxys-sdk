package assets

import (
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"sort"
)

// Tier is the profile of a game (GW_TIER_* in sdk/include/gw/gw_common.h). It determines the color format of
// image palettes.
type Tier int

const (
	Classic Tier = 0 // classic profile: colors are stored as RGB565, 2 bytes each
	Modern  Tier = 1 // modern profile: colors are stored as 0x00RRGGBB, 4 bytes each
)

// RGB is the color 0x00RRGGBB, the same as GW_RGB in gw.h.
func RGB(r, g, b uint8) uint32 {
	return uint32(r)<<16 | uint32(g)<<8 | uint32(b)
}

// RGB565 truncates a color to RGB565 (keeps the high bits of each component).
func RGB565(c uint32) uint16 {
	return uint16(c>>8&0xF800 | c>>5&0x07E0 | c>>3&0x001F)
}

// Expand565 expands RGB565 to 0x00RRGGBB by copying the high bits into the low bits, as the device does when it
// displays them.
func Expand565(v uint16) uint32 {
	r, g, b := uint32(v>>11), uint32(v>>5&63), uint32(v&31)
	return (r<<3|r>>2)<<16 | (g<<2|g>>4)<<8 | (b<<3 | b>>2)
}

// quantize converts a color to what this profile can show: classic truncates to RGB565 and expands again,
// modern leaves it unchanged.
func (t Tier) quantize(c uint32) uint32 {
	if t == Classic {
		return Expand565(RGB565(c))
	}
	return c
}

// The 15 named colors of the default palette (indexes 1–15), the same as in sdk/src/core/gw_render.c and gw.h.
var namedColors = [15]struct {
	char    byte
	r, g, b uint8
}{
	{'k', 0x00, 0x00, 0x00}, {'d', 0x55, 0x55, 0x60}, {'l', 0xAA, 0xAA, 0xB4}, {'w', 0xFF, 0xFF, 0xFF},
	{'r', 0xE8, 0x38, 0x38}, {'o', 0xF8, 0x90, 0x30}, {'y', 0xF8, 0xE0, 0x48}, {'g', 0x48, 0xC8, 0x48},
	{'e', 0x20, 0x78, 0x40}, {'c', 0x48, 0xD0, 0xE8}, {'b', 0x30, 0x60, 0xE0}, {'n', 0x18, 0x28, 0x78},
	{'p', 0x90, 0x48, 0xC8}, {'m', 0xF0, 0x70, 0xB8}, {'t', 0xA0, 0x68, 0x30},
}

// DefaultPalette returns the 8-bit colors of the default palette: 0 is transparent, 1–15 are named, 16–231 are
// a 6×6×6 cube and 232–255 are grays.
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

// defaultChars maps the characters of text pixel art to the default palette: '.' is transparent, letters are
// the named colors.
func defaultChars() map[byte]byte {
	m := map[byte]byte{'.': 0}
	for i, c := range namedColors {
		m[c.char] = byte(1 + i)
	}
	return m
}

// Palette encodes a GWPL palette: colors (0x00RRGGBB, 4 bytes each) for consecutive entries from index first.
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

// ownPalette converts an image to an indexed image with its own palette. Pixels with alpha below 128 are
// transparent (index 0); the others take their color according to the profile (quantize). Colors are sorted by
// value from index 1 up. With at most 255 colors the result equals the original; with more, a median cut
// reduces them to 255 and each pixel takes the average color of its group. Only integer arithmetic is used, and
// the result depends only on the pixels.
func ownPalette(img image.Image, tier Tier) (pixels []byte, colors []uint32) {
	b := img.Bounds()
	count := map[uint32]int{}
	raw := make([]int64, 0, b.Dx()*b.Dy()) // 0x00RRGGBB, -1 is transparent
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
		colors = []uint32{0} // a fully transparent image needs one color too
	}
	pixels = make([]byte, len(raw))
	for i, v := range raw {
		if v >= 0 {
			pixels[i] = index[uint32(v)]
		}
	}
	return pixels, colors
}

// medianCut divides the colors into n groups. Each step takes the group with the most pixels and cuts it along
// its widest component, at the median of the pixel count.
func medianCut(all []uint32, count map[uint32]int, n int) [][]uint32 {
	comp := func(v uint32, c int) int { return int(v >> (16 - 8*c) & 255) }
	boxes := [][]uint32{append([]uint32(nil), all...)}
	for len(boxes) < n {
		// Take the group with the most pixels that can still be cut (at least two colors); on a tie, the first
		// one.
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
