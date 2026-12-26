package assets

import (
	"encoding/binary"
	"fmt"
	"sort"
	"strings"
)

// 资源类型，与 gwa.h 一致。
const (
	TypeImage   = 1
	TypePalette = 2
	TypeSound   = 3
	TypeData    = 4
	TypeMap     = 5
	TypeFont    = 6
	TypeTFont   = 7 // 平滑字（GWTF，aafont.go）

	dirMagic = 0x53415747 // "GWAS"
	nameLen  = 24
)

// Asset 是一个编译好的资源。
type Asset struct {
	Name string
	Type uint32
	Data []byte
	// Image 是图像的大小和元数据，只用来生成资源头文件（见 header.go），不进资源数据。
	Image *ImageInfo
	// Map 是地图的大小，同样只用来生成资源头文件和总览图。
	Map *MapInfo
	// Font 是点阵字体（GWFN）的行高和字形数。
	Font *FontInfo
	// Native 表示是原生模式的素材（名字最后一段是 @native，见 IsNative）。
	Native bool
	// Note 是编译时发现的可疑之处（不是错误），gw assets 报给作者。
	Note string
}

// NativeSuffix 是原生模式的素材名的最后一段（docs/dev-platform.md 的素材表）：图和字按 480 行的原生画布做，三档比例共用。
const NativeSuffix = "@native"

// IsNative 判断资源名 name 是不是原生模式的素材。
func IsNative(name string) bool {
	return strings.HasSuffix(name, NativeSuffix)
}

// MapInfo 是一张文本地图的大小、物体数和它用的瓦片图。
type MapInfo struct {
	W, H, Objects int
	Tiles         string // map 行的 tiles=NAME（总览图用它画地图）
}

// MapObject 是地图里的一个物体。
type MapObject struct {
	Kind     byte
	Col, Row int
}

// EncodeMap 编码 GWMP 地图：cells 按行存放，objects 按行的顺序。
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

// ImageInfo 是一张图像的大小和素材里写的元数据。
type ImageInfo struct {
	W, H, Frames int
	Origin       *[2]int // origin=X,Y：原点（脚底、中心等）在一帧里的位置
	Box          *[4]int // box=X,Y,W,H：碰撞框在一帧里的位置和大小
	Anims        []Anim  // anim=NAME:FIRST-LAST@TICKS
	Palette      string  // 文本像素图的 palette=NAME：画它时要先启用的调色板（总览图用）
	Font         bool    // font 块：非 0 的像素是笔画，颜色由 gw_text_font 指定
}

// Anim 是图像里的一段动画：从 First 帧起的 Count 帧，每帧显示 Ticks 个游戏帧。
type Anim struct {
	Name                string
	First, Count, Ticks int
}

// Pack 把资源打成资源段：目录（按名字排序）加数据，每个资源按 4 字节对齐。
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

// ImageOwnPalette 编码自带调色板的索引图（GWIP）：colors 是索引 1 起的颜色（0x00RRGGBB），最多 255 种，
// 按档位存（经典档每个 2 字节的 RGB565，现代档每个 4 字节）。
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

// Image 编码 GWIM 索引图；pixels 依次是各帧，每帧 w×h 个调色板索引。
func Image(w, h, frames int, pixels []byte) ([]byte, error) {
	return Font(w, h, 0, frames, pixels)
}

// Font 编码一张当字体用的图像：第 i 帧是字符 first+i 的字形（first 为 0 表示从空格开始）。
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

// ParseImage 解析 GWIM 或 GWIP 图像：返回一帧的大小、帧数、各帧的像素（调色板索引）和图像自带的调色板
// （0x00RRGGBB，经典档的 RGB565 已展开；下标是调色板索引；GWIM 用系统的调色板，返回 nil）。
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
