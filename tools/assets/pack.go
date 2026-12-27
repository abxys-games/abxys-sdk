package assets

import (
	"encoding/binary"
	"fmt"
	"sort"
	"strings"
)

// Asset types, the same as in gwa.h.
const (
	TypeImage   = 1
	TypePalette = 2
	TypeSound   = 3
	TypeData    = 4
	TypeMap     = 5
	TypeFont    = 6
	TypeTFont   = 7 // smooth font (GWTF, aafont.go)

	dirMagic = 0x53415747 // "GWAS"
	nameLen  = 24
)

// Asset is one compiled asset.
type Asset struct {
	Name string
	Type uint32
	Data []byte
	// Image is the size and metadata of an image. It is used only to generate the asset header (see header.go)
	// and is not part of the asset data.
	Image *ImageInfo
	// Map is the size of a map, also used only for the asset header and the overview sheet.
	Map *MapInfo
	// Font is the line height and glyph count of a font (GWFN or GWTF).
	Font *FontInfo
	// Native reports that the asset is for native mode (the last part of its name is @native, see IsNative).
	Native bool
	// Note is something suspicious found while compiling (not an error). gw assets reports it to the author.
	Note string
}

// NativeSuffix is the last part of the name of an asset for native mode (see the asset table in
// docs/dev-platform.md): images and text made for the 480-line native canvas, shared by all three aspect
// ratios.
const NativeSuffix = "@native"

// IsNative reports whether the asset called name is for native mode.
func IsNative(name string) bool {
	return strings.HasSuffix(name, NativeSuffix)
}

// MapInfo is the size and object count of a text map, and the tile image it uses.
type MapInfo struct {
	W, H, Objects int
	Tiles         string // tiles=NAME on the map line (the overview sheet draws the map with it)
}

// MapObject is one object on a map.
type MapObject struct {
	Kind     byte
	Col, Row int
}

// EncodeMap encodes a GWMP map: cells are stored row by row, objects in row order.
func EncodeMap(w, h int, cells []uint16, objects []MapObject) []byte {
	out := make([]byte, 12, 12+2*len(cells)+6*len(objects))
	binary.LittleEndian.PutUint32(out[0:], 0x504D5747) // "GWMP"
	binary.LittleEndian.PutUint16(out[4:], uint16(w))
	binary.LittleEndian.PutUint16(out[6:], uint16(h))
	binary.LittleEndian.PutUint16(out[8:], uint16(len(objects)))
	for _, c := range cells {
		out = binary.LittleEndian.AppendUint16(out, c)
	}
	for _, o := range objects {
		out = append(out, o.Kind, 0)
		out = binary.LittleEndian.AppendUint16(out, uint16(o.Col))
		out = binary.LittleEndian.AppendUint16(out, uint16(o.Row))
	}
	return out
}

// ImageInfo is the size of an image and the metadata written in the assets.
type ImageInfo struct {
	W, H, Frames int
	Origin       *[2]int // origin=X,Y: position of the origin (feet, center, etc.) in a frame
	Box          *[4]int // box=X,Y,W,H: position and size of the collision box in a frame
	Anims        []Anim  // anim=NAME:FIRST-LAST@TICKS
	Palette      string  // palette=NAME of text pixel art: the palette to enable before drawing it (for the overview sheet)
	Font         bool    // font block: pixels other than 0 are strokes, colored by gw_text_font
}

// Anim is an animation in an image: Count frames starting at frame First, each shown for Ticks game frames.
type Anim struct {
	Name                string
	First, Count, Ticks int
}

// Pack builds an asset section: a directory (sorted by name) followed by the data, with each asset aligned to 4
// bytes.
func Pack(list []Asset) ([]byte, error) {
	sorted := append([]Asset(nil), list...)
	sort.Slice(sorted, func(i, j int) bool { return sorted[i].Name < sorted[j].Name })
	for i, a := range sorted {
		if a.Name == "" || len(a.Name) >= nameLen {
			return nil, fmt.Errorf("asset name %q must be 1..%d bytes", a.Name, nameLen-1)
		}
		if i > 0 && sorted[i-1].Name == a.Name {
			return nil, fmt.Errorf("duplicate asset name %q", a.Name)
		}
	}
	out := make([]byte, 8+len(sorted)*36)
	binary.LittleEndian.PutUint32(out[0:], dirMagic)
	binary.LittleEndian.PutUint32(out[4:], uint32(len(sorted)))
	for i, a := range sorted {
		for len(out)%4 != 0 {
			out = append(out, 0)
		}
		e := out[8+i*36:]
		copy(e[:nameLen], a.Name)
		binary.LittleEndian.PutUint32(e[24:], a.Type)
		binary.LittleEndian.PutUint32(e[28:], uint32(len(out)))
		binary.LittleEndian.PutUint32(e[32:], uint32(len(a.Data)))
		out = append(out, a.Data...)
	}
	return out, nil
}

// ImageOwnPalette encodes an indexed image with its own palette (GWIP). colors are the colors from index 1 up
// (0x00RRGGBB), at most 255, stored according to the profile (2-byte RGB565 for classic, 4 bytes each for
// modern).
func ImageOwnPalette(w, h, frames int, pixels []byte, colors []uint32, tier Tier) ([]byte, error) {
	if len(colors) < 1 || len(colors) > 255 {
		return nil, fmt.Errorf("an image palette has 1..255 colors, got %d", len(colors))
	}
	plain, err := Image(w, h, frames, pixels)
	if err != nil {
		return nil, err
	}
	size := 2
	if tier == Modern {
		size = 4
	}
	out := make([]byte, 0, len(plain)+4+size*len(colors))
	out = append(out, plain[:12]...)
	binary.LittleEndian.PutUint32(out[0:], 0x50495747) // "GWIP"
	out = append(out, byte(len(colors)), byte(size), 0, 0)
	for _, c := range colors {
		if tier == Modern {
			out = binary.LittleEndian.AppendUint32(out, c)
		} else {
			out = binary.LittleEndian.AppendUint16(out, RGB565(c))
		}
	}
	return append(out, plain[12:]...), nil
}

// Image encodes a GWIM indexed image. pixels holds the frames one after another, each w×h palette indexes.
func Image(w, h, frames int, pixels []byte) ([]byte, error) {
	return Font(w, h, 0, frames, pixels)
}

// Font encodes an image used as a font: frame i is the glyph of character first+i (first is 0 to start at the
// space).
func Font(w, h, first, frames int, pixels []byte) ([]byte, error) {
	if first < 0 || first > 126 {
		return nil, fmt.Errorf("bad first character %d", first)
	}
	if w <= 0 || h <= 0 || frames <= 0 || w > 0xFFFF || h > 0xFFFF || frames > 0xFFFF || len(pixels) != w*h*frames {
		return nil, fmt.Errorf("bad image %dx%d with %d frames and %d pixels", w, h, frames, len(pixels))
	}
	out := make([]byte, 12, 12+len(pixels))
	binary.LittleEndian.PutUint32(out[0:], 0x4D495747) // "GWIM"
	binary.LittleEndian.PutUint16(out[4:], uint16(w))
	binary.LittleEndian.PutUint16(out[6:], uint16(h))
	binary.LittleEndian.PutUint16(out[8:], uint16(frames))
	binary.LittleEndian.PutUint16(out[10:], uint16(first))
	return append(out, pixels...), nil
}

// ParseImage parses a GWIM or GWIP image. It returns the size of a frame, the number of frames, the pixels of
// all frames (palette indexes) and the palette of the image (0x00RRGGBB, with classic RGB565 expanded; indexed
// by palette index; nil for GWIM, which uses the system palette).
func ParseImage(data []byte) (w, h, frames int, pixels []byte, palette []uint32, err error) {
	if len(data) < 12 {
		return 0, 0, 0, nil, nil, fmt.Errorf("image is too short")
	}
	magic := binary.LittleEndian.Uint32(data)
	w, h, frames = int(binary.LittleEndian.Uint16(data[4:])), int(binary.LittleEndian.Uint16(data[6:])), int(binary.LittleEndian.Uint16(data[8:]))
	body := data[12:]
	switch magic {
	case 0x4D495747:
	case 0x50495747:
		if len(body) < 4 || int(body[0]) < 1 || (body[1] != 2 && body[1] != 4) || len(body) < 4+int(body[1])*int(body[0]) {
			return 0, 0, 0, nil, nil, fmt.Errorf("bad image palette")
		}
		n, size := int(body[0]), int(body[1])
		palette = make([]uint32, n+1)
		for i := 0; i < n; i++ {
			if size == 4 {
				palette[1+i] = binary.LittleEndian.Uint32(body[4+4*i:])
			} else {
				palette[1+i] = Expand565(binary.LittleEndian.Uint16(body[4+2*i:]))
			}
		}
		body = body[4+size*n:]
	default:
		return 0, 0, 0, nil, nil, fmt.Errorf("not an image")
	}
	if len(body) != w*h*frames {
		return 0, 0, 0, nil, nil, fmt.Errorf("image has %d pixel bytes, want %d", len(body), w*h*frames)
	}
	return w, h, frames, body, palette, nil
}
