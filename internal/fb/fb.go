// Package fb 处理画面：与 PNG 互相转换、读原始转储、逐像素比较。
// 像素是 0x00RRGGBB。Host Runtime 的画面本来就是这种格式；gwemu 和封面是 RGB565，展开到 8 位时把高位复制到低位，
// 与设备显示时一致，所以同一个画面不管从哪里截出来都相同，PNG 往返也不丢信息。
package fb

import (
	"encoding/binary"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"os"
)

// Frame 是按行存放的像素，每个是 0x00RRGGBB。
type Frame struct {
	W, H int
	Pix  []uint32
}

// FromRaw 读 Host Runtime 的原始画面：每像素 4 字节，小端的 0x00RRGGBB（ffmpeg 的 bgr0）。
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

// Raw 返回 Host Runtime 格式的原始字节：每像素 4 字节，小端的 0x00RRGGBB（ffmpeg 的 bgr0）。
func (f *Frame) Raw() []byte {
	out := make([]byte, len(f.Pix)*4)
	for i, p := range f.Pix {
		binary.LittleEndian.PutUint32(out[4*i:], p)
	}
	return out
}

// FromRaw565 读小端 RGB565 的原始字节（gwemu 的截图、游戏包里的封面）。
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

// Raw565 返回截成 RGB565 的小端原始字节（写进游戏包的封面）。
func (f *Frame) Raw565() []byte {
	out := make([]byte, len(f.Pix)*2)
	for i, p := range f.Pix {
		binary.LittleEndian.PutUint16(out[2*i:], Pack565(p))
	}
	return out
}

// RGB 拆出 8 位分量。
func RGB(p uint32) (r, g, b uint8) {
	return uint8(p >> 16), uint8(p >> 8), uint8(p)
}

// Pack 把 8 位分量合成 0x00RRGGBB。
func Pack(r, g, b uint8) uint32 {
	return uint32(r)<<16 | uint32(g)<<8 | uint32(b)
}

// Pack565 截成 RGB565（每个分量取高位）。
func Pack565(p uint32) uint16 {
	return uint16(p>>8&0xF800 | p>>5&0x07E0 | p>>3&0x001F)
}

// Expand565 把 RGB565 展开成 0x00RRGGBB：高位复制到低位。
func Expand565(v uint16) uint32 {
	r, g, b := uint32(v>>11), uint32(v>>5&63), uint32(v&31)
	return (r<<3|r>>2)<<16 | (g<<2|g>>4)<<8 | (b<<3 | b>>2)
}

// Image 转成不透明的 NRGBA 图像。
func (f *Frame) Image() *image.NRGBA {
	img := image.NewNRGBA(image.Rect(0, 0, f.W, f.H))
	for i, p := range f.Pix {
		r, g, b := RGB(p)
		img.Pix[4*i], img.Pix[4*i+1], img.Pix[4*i+2], img.Pix[4*i+3] = r, g, b, 0xFF
	}
	return img
}

// FromImage 取图像的颜色（不透明度不管）。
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

// Crop 取出左上角在 (x, y)、宽 w 高 h 的一块，这一块必须全在画面里。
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

// WritePNG 保存为 PNG。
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

// ReadPNG 读 PNG。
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

// Diff 是两帧的差异。Count 为 0 表示完全相同。
type Diff struct {
	Count          int // 不同的像素数
	FirstX, FirstY int // 第一个不同的像素（按行扫描）
}

// Compare 逐像素比较两帧；尺寸不同时返回错误。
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

// DiffImage 画出差异：相同的像素变暗，不同的像素标成品红。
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
