// Package fb handles pictures: converting to and from PNG, reading raw dumps and comparing pixel by pixel.
// Pixels are 0x00RRGGBB. The Host Runtime already uses this format. gwemu and covers use RGB565, which is
// expanded to 8 bits by copying the high bits into the low bits, as the device does when it displays them. The
// same picture is therefore equal wherever it was captured, and a round trip through PNG loses nothing.
package fb

import (
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"os"
)

// Frame is pixels stored row by row, each 0x00RRGGBB.
type Frame struct {
	W, H int
	Pix  []uint32
}

// FromRaw reads a raw Host Runtime frame: 4 bytes per pixel, little-endian 0x00RRGGBB (bgr0 in ffmpeg).
func FromRaw(data []byte, w, h int) (*Frame, error) {
	if len(data) != w*h*4 {
		return nil, fmt.Errorf("raw frame is %d bytes, want %d (%dx%d, 4 bytes a pixel)", len(data), w*h*4, w, h)
	}
	f := &Frame{W: w, H: h, Pix: make([]uint32, w*h)}
	for i := range f.Pix {
		f.Pix[i] = binary.LittleEndian.Uint32(data[4*i:]) & 0xFFFFFF
	}
	return f, nil
}

// Raw returns the raw bytes in Host Runtime format: 4 bytes per pixel, little-endian 0x00RRGGBB (bgr0 in
// ffmpeg).
func (f *Frame) Raw() []byte {
	out := make([]byte, len(f.Pix)*4)
	for i, p := range f.Pix {
		binary.LittleEndian.PutUint32(out[4*i:], p)
	}
	return out
}

// FromRaw565 reads raw little-endian RGB565 bytes (gwemu screenshots, covers in game packages).
func FromRaw565(data []byte, w, h int) (*Frame, error) {
	if len(data) != w*h*2 {
		return nil, fmt.Errorf("raw frame is %d bytes, want %d (%dx%d RGB565)", len(data), w*h*2, w, h)
	}
	f := &Frame{W: w, H: h, Pix: make([]uint32, w*h)}
	for i := range f.Pix {
		f.Pix[i] = Expand565(binary.LittleEndian.Uint16(data[2*i:]))
	}
	return f, nil
}

// Raw565 returns raw little-endian bytes truncated to RGB565 (the cover written to a game package).
func (f *Frame) Raw565() []byte {
	out := make([]byte, len(f.Pix)*2)
	for i, p := range f.Pix {
		binary.LittleEndian.PutUint16(out[2*i:], Pack565(p))
	}
	return out
}

// RGB splits a pixel into 8-bit components.
func RGB(p uint32) (r, g, b uint8) {
	return uint8(p >> 16), uint8(p >> 8), uint8(p)
}

// Pack combines 8-bit components into 0x00RRGGBB.
func Pack(r, g, b uint8) uint32 {
	return uint32(r)<<16 | uint32(g)<<8 | uint32(b)
}

// Pack565 truncates to RGB565 (keeps the high bits of each component).
func Pack565(p uint32) uint16 {
	return uint16(p>>8&0xF800 | p>>5&0x07E0 | p>>3&0x001F)
}

// Expand565 expands RGB565 to 0x00RRGGBB by copying the high bits into the low bits.
func Expand565(v uint16) uint32 {
	r, g, b := uint32(v>>11), uint32(v>>5&63), uint32(v&31)
	return (r<<3|r>>2)<<16 | (g<<2|g>>4)<<8 | (b<<3 | b>>2)
}

// Image converts to an opaque NRGBA image.
func (f *Frame) Image() *image.NRGBA {
	img := image.NewNRGBA(image.Rect(0, 0, f.W, f.H))
	for i, p := range f.Pix {
		r, g, b := RGB(p)
		img.Pix[4*i], img.Pix[4*i+1], img.Pix[4*i+2], img.Pix[4*i+3] = r, g, b, 0xFF
	}
	return img
}

// FromImage takes the colors of an image (opacity is ignored).
func FromImage(img image.Image) *Frame {
	b := img.Bounds()
	f := &Frame{W: b.Dx(), H: b.Dy(), Pix: make([]uint32, b.Dx()*b.Dy())}
	for y := 0; y < f.H; y++ {
		for x := 0; x < f.W; x++ {
			c := color.NRGBAModel.Convert(img.At(b.Min.X+x, b.Min.Y+y)).(color.NRGBA)
			f.Pix[y*f.W+x] = Pack(c.R, c.G, c.B)
		}
	}
	return f
}

// Crop returns the part with its top left corner at (x, y), w wide and h high. The part must lie entirely
// inside the picture.
func (f *Frame) Crop(x, y, w, h int) (*Frame, error) {
	if x < 0 || y < 0 || w < 1 || h < 1 || w > f.W-x || h > f.H-y {
		return nil, fmt.Errorf("the part %d,%d,%dx%d is not inside the %dx%d picture", x, y, w, h, f.W, f.H)
	}
	out := &Frame{W: w, H: h, Pix: make([]uint32, 0, w*h)}
	for row := y; row < y+h; row++ {
		out.Pix = append(out.Pix, f.Pix[row*f.W+x:row*f.W+x+w]...)
	}
	return out, nil
}

// WritePNG saves the frame as a PNG.
func (f *Frame) WritePNG(path string) error {
	out, err := os.Create(path)
	if err != nil {
		return err
	}
	if err := png.Encode(out, f.Image()); err != nil {
		out.Close()
		return err
	}
	return out.Close()
}

// ReadPNG reads a PNG.
func ReadPNG(path string) (*Frame, error) {
	in, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer in.Close()
	img, err := png.Decode(in)
	if err != nil {
		return nil, fmt.Errorf("%s: %w", path, err)
	}
	return FromImage(img), nil
}

// Diff is the difference between two frames. A Count of 0 means they are identical.
type Diff struct {
	Count          int // number of pixels that differ
	FirstX, FirstY int // the first pixel that differs (scanning row by row)
}

// Compare compares two frames pixel by pixel. It returns an error if their sizes differ.
func Compare(want, got *Frame) (Diff, error) {
	if want.W != got.W || want.H != got.H {
		return Diff{}, fmt.Errorf("size %dx%d, want %dx%d", got.W, got.H, want.W, want.H)
	}
	d := Diff{FirstX: -1, FirstY: -1}
	for i := range want.Pix {
		if want.Pix[i] != got.Pix[i] {
			if d.Count == 0 {
				d.FirstX, d.FirstY = i%want.W, i/want.W
			}
			d.Count++
		}
	}
	return d, nil
}

// DiffImage draws the difference: equal pixels are darkened, different pixels are magenta.
func DiffImage(want, got *Frame) *Frame {
	out := &Frame{W: got.W, H: got.H, Pix: make([]uint32, len(got.Pix))}
	for i, p := range got.Pix {
		if i < len(want.Pix) && want.Pix[i] == p {
			r, g, b := RGB(p)
			out.Pix[i] = Pack(r/4, g/4, b/4)
		} else {
			out.Pix[i] = 0xFF00FF
		}
	}
	return out
}
