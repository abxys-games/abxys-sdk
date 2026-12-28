package packager

import (
	"encoding/binary"
	"errors"
	"fmt"
	"hash/crc32"
)

// Same as in sdk/include/gw/gwp.h.
const (
	Magic         = 0x4B505747 // "GWPK"
	Format        = 1
	HeaderSize    = 144
	SectionSize   = 24
	SectionAlign  = 32
	CoverWidth    = 128
	CoverHeight   = 128
	Cover2xWidth  = 256 // the optional large cover
	Cover2xHeight = 256

	SectionCode    = 1
	SectionReloc   = 2
	SectionCover   = 3
	SectionAssets  = 4
	SectionCover2x = 5
	// SectionSignature is the platform signature, always last (see sign.go).
	SectionSignature = 6
	// SectionAssetsClassic holds assets in classic format, used when a modern game compatible with G&W runs on
	// the G&W in the classic profile. Only such games have it.
	SectionAssetsClassic = 7
	// SectionScreens tells which screen modes the game has (gwp_screens in gwp.h). Games with only the pixel
	// mode do not have it.
	SectionScreens = 8
	// SectionFile is a file in a system package (system.go).
	SectionFile = 9
	// SectionRecords holds the ranked modes and achievements (gwp_records in gwp.h). Games that declare none do
	// not have it.
	SectionRecords = 10
	// SectionNetplay holds the online modes (gwp_netplay in gwp.h). Games that declare none do not have it.
	SectionNetplay = 11
	// SectionNameZh is the name in Simplified Chinese as UTF-8, ending with a 0 (GWP_SECTION_NAME_ZH in
	// firmware/apps/library.h). Games without a Chinese name do not have it.
	SectionNameZh = 12
	// NameZhLen is the maximum number of bytes in the Chinese name, including the final 0.
	NameZhLen = 48

	ProfileAny       = 0
	ProfileARMv7EMDP = 1
	ProfileAArch64   = 2
)

// SectionNames are the names of the section types, for output.
var SectionNames = map[uint32]string{SectionCode: "code", SectionReloc: "reloc", SectionCover: "cover", SectionAssets: "assets",
	SectionCover2x: "cover2x", SectionSignature: "signature", SectionAssetsClassic: "assets-classic",
	SectionScreens: "screens", SectionFile: "file", SectionRecords: "records", SectionNetplay: "netplay",
	SectionNameZh: "name-zh", SectionDigests: "digests"}

// Flags of the screens section (GWP_SCREENS_* in gwp.h): whether the game has hd, and which native ratios it
// has.
const (
	ScreensHD   = 1
	Screens4x3  = 2
	Screens3x2  = 4
	Screens16x9 = 8
	// ScreensHDOnly: the game has no pixel layer (game.json "hd_only").
	ScreensHDOnly = 16
)

// Ratio is one native ratio (docs/sdk-and-abi.md): how it is written in game.json, its flag in the screens
// section, and the width of its canvas (the height is always 480).
type Ratio struct {
	Name  string
	Flag  uint32
	Width int
}

// Ratios are the three native ratios, the same as GW_NATIVE_WIDTH_* in gw_api.h.
var Ratios = []Ratio{{"4:3", Screens4x3, 640}, {"3:2", Screens3x2, 720}, {"16:9", Screens16x9, 853}}

// NativeHeight is the height of the native canvas (GW_NATIVE_HEIGHT).
const NativeHeight = 480

// ScreensBytes is the content of the screens section (gwp_screens in gwp.h): 4 bytes of flags.
func ScreensBytes(flags uint32) []byte {
	return binary.LittleEndian.AppendUint32(nil, flags)
}

// Header is the game information in the header of a .gwp file.
type Header struct {
	ABIMajor, ABIMinor uint16
	ID, Name           string
	Version            [3]uint16
	FPS                uint8
	Tier               uint8  // GW_TIER_*: 0 classic, 1 modern
	Width, Height      uint16 // 320×240 for classic; 0×240 for modern (the device gives the width)
	Buttons            uint32
	HeapSize           uint32
	StackSize          uint32
}

// Section is one section. MemSize is only meaningful for a code section: the memory it uses when loaded
// (including BSS).
type Section struct {
	Type, Profile uint32
	Data          []byte
	MemSize       uint32

	Offset, CRC uint32 // filled in when reading
	CRCOK       bool
}

// Write builds the content of a .gwp file.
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

// Read parses a .gwp file and checks the CRC of the header and of each section. It returns an error if the
// header is damaged; if the CRC of a section is wrong, its CRCOK is false.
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
	if HasDigests(data) {
		if _, err := readDigests(data); err != nil {
			return h, nil, err
		}
	}
	var secs []Section
	for i := uint32(0); i < count; i++ {
		if (i > 0 || !HasDigests(data)) && le.Uint32(data[off+i*SectionSize:]) == SectionDigests {
			return h, nil, errors.New("the digests section is not the first section")
		}
		d := data[off+i*SectionSize:]
		s := Section{Type: le.Uint32(d), Profile: le.Uint32(d[4:]), Offset: le.Uint32(d[8:]), CRC: le.Uint32(d[16:]), MemSize: le.Uint32(d[20:])}
		size := le.Uint32(d[12:])
		if uint64(s.Offset)+uint64(size) > uint64(len(data)) || s.Offset%SectionAlign != 0 {
			return h, nil, fmt.Errorf("section %d is outside the file or misaligned", i)
		}
		s.Data = data[s.Offset : s.Offset+size]
		s.CRCOK = crc32.ChecksumIEEE(s.Data) == s.CRC
		if s.Type == SectionSignature && HasDigests(data) {
			s.CRCOK = s.CRC == 0 // always 0, so that signing changes only this section
		}
		secs = append(secs, s)
	}
	return h, secs, nil
}
