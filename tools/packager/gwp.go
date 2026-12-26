package packager

import (
	"encoding/binary"
	"errors"
	"fmt"
	"hash/crc32"
)

// 与 sdk/include/gw/gwp.h 一致。
const (
	Magic         = 0x4B505747 // "GWPK"
	Format        = 1
	HeaderSize    = 144
	SectionSize   = 24
	SectionAlign  = 32
	CoverWidth    = 128
	CoverHeight   = 128
	Cover2xWidth  = 256 // 可选的大封面
	Cover2xHeight = 256

	SectionCode    = 1
	SectionReloc   = 2
	SectionCover   = 3
	SectionAssets  = 4
	SectionCover2x = 5
	// SectionSignature 是平台签名，总在最后（见 sign.go）。
	SectionSignature = 6
	// SectionAssetsClassic 是经典档格式的素材：兼容 G&W 的现代档游戏才有，G&W 按经典档运行它时用。
	SectionAssetsClassic = 7
	// SectionScreens 是游戏做了哪几层画面（gwp.h 的 gwp_screens）：只有像素一层的游戏没有这一段。
	SectionScreens = 8
	// SectionFile 是系统包里的一个文件（system.go）。
	SectionFile = 9
	// SectionRecords 是上榜的模式和成就（gwp.h 的 gwp_records）：没有声明的游戏没有这一段。
	SectionRecords = 10
	// SectionNetplay 是联网模式（gwp.h 的 gwp_netplay）：没有声明的游戏没有这一段。
	SectionNetplay = 11
	// SectionNameZh 是简体中文的名字，UTF-8，以 0 结尾（firmware/apps/library.h 的 GWP_SECTION_NAME_ZH）：没有中文名的游戏没有这一段。
	SectionNameZh = 12
	// NameZhLen 是中文名连结尾的 0 最多多少字节。
	NameZhLen = 48

	ProfileAny       = 0
	ProfileARMv7EMDP = 1
	ProfileAArch64   = 2
)

// SectionNames 是段类型的名字，用于输出。
var SectionNames = map[uint32]string{SectionCode: "code", SectionReloc: "reloc", SectionCover: "cover", SectionAssets: "assets",
	SectionCover2x: "cover2x", SectionSignature: "signature", SectionAssetsClassic: "assets-classic",
	SectionScreens: "screens", SectionFile: "file", SectionRecords: "records", SectionNetplay: "netplay",
	SectionNameZh: "name-zh"}

// 画面段的标志（gwp.h 的 GWP_SCREENS_*）：做了高清，做了哪几档原生。
const (
	ScreensHD   = 1
	Screens4x3  = 2
	Screens3x2  = 4
	Screens16x9 = 8
)

// Ratio 是原生的一档（docs/sdk-and-abi.md 的“原生按屏幕比例排版”）：game.json 里的写法、画面段的标志位、画布的宽（高都是 480）。
type Ratio struct {
	Name  string
	Flag  uint32
	Width int
}

// Ratios 是原生的三档，和 gw_api.h 的 GW_NATIVE_WIDTH_* 一致。
var Ratios = []Ratio{{"4:3", Screens4x3, 640}, {"3:2", Screens3x2, 720}, {"16:9", Screens16x9, 853}}

// NativeHeight 是原生画布的高（GW_NATIVE_HEIGHT）。
const NativeHeight = 480

// ScreensBytes 是画面段的内容（gwp.h 的 gwp_screens）：4 字节的标志。
func ScreensBytes(flags uint32) []byte {
	return binary.LittleEndian.AppendUint32(nil, flags)
}

// Header 是 .gwp 文件头里的游戏信息。
type Header struct {
	ABIMajor, ABIMinor uint16
	ID, Name           string
	Version            [3]uint16
	FPS                uint8
	Tier               uint8  // GW_TIER_*：0 经典档，1 现代档
	Width, Height      uint16 // 经典档 320×240；现代档 0×240（宽度由设备给出）
	Buttons            uint32
	HeapSize           uint32
	StackSize          uint32
}

// Section 是一个段。MemSize 只对代码段有意义：载入后占用的内存（含 BSS）。
type Section struct {
	Type, Profile uint32
	Data          []byte
	MemSize       uint32

	Offset, CRC uint32 // 读取时填写
	CRCOK       bool
}

// Write 生成 .gwp 文件的内容。
func Write(h Header, sections []Section) ([]byte, error) {
	if len(h.ID) >= 64 || len(h.Name) >= 32 {
		return nil, errors.New("id must be shorter than 64 bytes and name shorter than 32 bytes")
	}
	le := binary.LittleEndian
	out := make([]byte, HeaderSize+SectionSize*len(sections))
	le.PutUint32(out[0:], Magic)
	le.PutUint16(out[4:], Format)
	le.PutUint16(out[6:], HeaderSize)
	le.PutUint16(out[8:], h.ABIMajor)
	le.PutUint16(out[10:], h.ABIMinor)
	copy(out[12:76], h.ID)
	copy(out[76:108], h.Name)
	for i, v := range h.Version {
		le.PutUint16(out[108+2*i:], v)
	}
	out[114] = h.FPS
	out[115] = h.Tier
	le.PutUint16(out[116:], h.Width)
	le.PutUint16(out[118:], h.Height)
	le.PutUint32(out[120:], h.Buttons)
	le.PutUint32(out[124:], h.HeapSize)
	le.PutUint32(out[128:], h.StackSize)
	le.PutUint32(out[132:], uint32(len(sections)))
	le.PutUint32(out[136:], HeaderSize)
	for i, s := range sections {
		for len(out)%SectionAlign != 0 {
			out = append(out, 0)
		}
		d := out[HeaderSize+SectionSize*i:]
		le.PutUint32(d[0:], s.Type)
		le.PutUint32(d[4:], s.Profile)
		le.PutUint32(d[8:], uint32(len(out)))
		le.PutUint32(d[12:], uint32(len(s.Data)))
		le.PutUint32(d[16:], crc32.ChecksumIEEE(s.Data))
		le.PutUint32(d[20:], s.MemSize)
		out = append(out, s.Data...)
	}
	le.PutUint32(out[140:], crc32.ChecksumIEEE(out[:HeaderSize]))
	return out, nil
}

// Read 解析 .gwp 文件并校验文件头和各段的 CRC。文件头损坏时返回错误；段的 CRC 不对时 CRCOK 为 false。
func Read(data []byte) (Header, []Section, error) {
	le := binary.LittleEndian
	var h Header
	if len(data) < HeaderSize || le.Uint32(data) != Magic {
		return h, nil, errors.New("not a .gwp file (bad magic)")
	}
	if f := le.Uint16(data[4:]); f != Format {
		return h, nil, fmt.Errorf("unsupported .gwp format %d", f)
	}
	hdr := append([]byte(nil), data[:HeaderSize]...)
	want := le.Uint32(hdr[140:])
	le.PutUint32(hdr[140:], 0)
	if crc32.ChecksumIEEE(hdr) != want {
		return h, nil, errors.New("header CRC mismatch: the file is damaged")
	}
	cstr := func(b []byte) string {
		for i, c := range b {
			if c == 0 {
				return string(b[:i])
			}
		}
		return string(b)
	}
	h.ABIMajor, h.ABIMinor = le.Uint16(data[8:]), le.Uint16(data[10:])
	h.ID, h.Name = cstr(data[12:76]), cstr(data[76:108])
	for i := range h.Version {
		h.Version[i] = le.Uint16(data[108+2*i:])
	}
	h.FPS, h.Tier = data[114], data[115]
	h.Width, h.Height = le.Uint16(data[116:]), le.Uint16(data[118:])
	h.Buttons, h.HeapSize, h.StackSize = le.Uint32(data[120:]), le.Uint32(data[124:]), le.Uint32(data[128:])
	count, off := le.Uint32(data[132:]), le.Uint32(data[136:])
	if count > 64 || uint64(off)+uint64(count)*SectionSize > uint64(len(data)) {
		return h, nil, errors.New("section directory is outside the file")
	}
	var secs []Section
	for i := uint32(0); i < count; i++ {
		d := data[off+i*SectionSize:]
		s := Section{Type: le.Uint32(d), Profile: le.Uint32(d[4:]), Offset: le.Uint32(d[8:]), CRC: le.Uint32(d[16:]), MemSize: le.Uint32(d[20:])}
		size := le.Uint32(d[12:])
		if uint64(s.Offset)+uint64(size) > uint64(len(data)) || s.Offset%SectionAlign != 0 {
			return h, nil, fmt.Errorf("section %d is outside the file or misaligned", i)
		}
		s.Data = data[s.Offset : s.Offset+size]
		s.CRCOK = crc32.ChecksumIEEE(s.Data) == s.CRC
		secs = append(secs, s)
	}
	return h, secs, nil
}
