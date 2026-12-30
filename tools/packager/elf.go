// Package packager converts the ELF file of a game to the code section and relocation table of a .gwp, and
// reads and writes .gwp files (see sdk/include/gw/gwp.h for the format).
package packager

import (
	"debug/elf"
	"encoding/binary"
	"fmt"
	"sort"
)

// Code is the code section extracted from the ELF file, ready to be put into a game package.
type Code struct {
	Profile   uint32   // architecture profile (ProfileARMv7EMDP or ProfileAArch64)
	Image     []byte   // code and data linked at address 0
	BSS       uint32   // number of bytes after Image to clear to zero
	Entry     uint32   // offset of gw_main (the lowest bit is 1 for Thumb)
	InitArray uint32   // offset of .init_array
	InitCount uint32   // number of entries in .init_array
	Text      uint32   // this many bytes at the beginning are instructions, the rest is data
	Flags     uint32   // CodePausesOnWake
	Relocs    []uint32 // offsets of the words that need the load address added (32-bit for armv7em-dp, 64-bit for aarch64), in ascending order

	BadRelocs []BadReloc // absolute relocations that are not supported
	Symbols   []string   // names of all defined functions (gw validate looks for the system math library in them)
}

// BadReloc is a relocation that is not supported.
type BadReloc struct {
	Type     string
	Offset   uint32
	Function string // the function it is in, empty if not found
}

// Relocations that need no processing: relative jumps, calls and addresses are the same wherever the code is
// loaded.
var pcRelative = map[elf.R_ARM]bool{
	elf.R_ARM_NONE: true, elf.R_ARM_REL32: true, elf.R_ARM_THM_PC22: true, elf.R_ARM_THM_PC8: true,
	elf.R_ARM_CALL: true, elf.R_ARM_JUMP24: true, elf.R_ARM_THM_JUMP24: true, elf.R_ARM_V4BX: true,
	elf.R_ARM_PREL31: true, elf.R_ARM_MOVW_PREL_NC: true, elf.R_ARM_MOVT_PREL: true,
	elf.R_ARM_THM_MOVW_PREL_NC: true, elf.R_ARM_THM_MOVT_PREL: true, elf.R_ARM_THM_JUMP19: true,
	elf.R_ARM_THM_ALU_PREL_11_0: true, elf.R_ARM_THM_PC12: true, elf.R_ARM_THM_JUMP11: true,
	elf.R_ARM_THM_JUMP8: true,
}

// AArch64 relocations that need no processing: PC-relative jumps and addresses, and page addressing (ADRP plus
// an offset in the page). Page addressing requires a load address aligned to 4 KB, which the loader guarantees.
var aarch64Relative = map[elf.R_AARCH64]bool{
	elf.R_AARCH64_NONE: true, elf.R_AARCH64_PREL64: true, elf.R_AARCH64_PREL32: true, elf.R_AARCH64_PREL16: true,
	elf.R_AARCH64_LD_PREL_LO19: true, elf.R_AARCH64_ADR_PREL_LO21: true,
	elf.R_AARCH64_ADR_PREL_PG_HI21: true, elf.R_AARCH64_ADR_PREL_PG_HI21_NC: true,
	elf.R_AARCH64_ADD_ABS_LO12_NC: true, elf.R_AARCH64_LDST8_ABS_LO12_NC: true, elf.R_AARCH64_LDST16_ABS_LO12_NC: true,
	elf.R_AARCH64_LDST32_ABS_LO12_NC: true, elf.R_AARCH64_LDST64_ABS_LO12_NC: true, elf.R_AARCH64_LDST128_ABS_LO12_NC: true,
	elf.R_AARCH64_TSTBR14: true, elf.R_AARCH64_CONDBR19: true, elf.R_AARCH64_JUMP26: true, elf.R_AARCH64_CALL26: true,
}

// Convert reads the ELF file of a game (linked at 0 with --emit-relocs) and extracts the code section and
// relocation table.
func Convert(path string) (*Code, error) {
	f, err := elf.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	c := &Code{}
	word := uint32(4) // bytes in an address
	switch {
	case f.Machine == elf.EM_ARM && f.Class == elf.ELFCLASS32:
		c.Profile = ProfileARMv7EMDP
	case f.Machine == elf.EM_AARCH64 && f.Class == elf.ELFCLASS64:
		c.Profile, word = ProfileAArch64, 8
	default:
		return nil, fmt.Errorf("%s is not a 32-bit Arm or AArch64 ELF", path)
	}
	syms, err := f.Symbols()
	if err != nil {
		return nil, fmt.Errorf("%s: no symbol table: %v", path, err)
	}
	var memEnd uint64
	type span struct{ start, end uint64 }
	var progbits []span
	for _, s := range f.Sections {
		if s.Flags&elf.SHF_ALLOC == 0 || s.Size == 0 {
			continue
		}
		end := s.Addr + s.Size
		if end > 16<<20 {
			return nil, fmt.Errorf("section %s ends at 0x%x; games are linked at address 0", s.Name, end)
		}
		memEnd = max(memEnd, end)
		if s.Type == elf.SHT_NOBITS {
			continue
		}
		progbits = append(progbits, span{s.Addr, end})
		if uint64(len(c.Image)) < end {
			c.Image = append(c.Image, make([]byte, end-uint64(len(c.Image)))...)
		}
		data, err := s.Data()
		if err != nil {
			return nil, err
		}
		copy(c.Image[s.Addr:], data)
	}
	for _, s := range f.Sections {
		if s.Flags&elf.SHF_ALLOC != 0 && s.Type == elf.SHT_NOBITS && s.Size > 0 && s.Addr < uint64(len(c.Image)) {
			return nil, fmt.Errorf("section %s (no data) lies inside the loaded image; check the linker script", s.Name)
		}
	}
	c.BSS = uint32(memEnd - uint64(len(c.Image)))

	funcAt := func(off uint32) string {
		for _, s := range syms {
			if elf.ST_TYPE(s.Info) == elf.STT_FUNC && uint64(off) >= s.Value&^1 && uint64(off) < (s.Value&^1)+s.Size {
				return s.Name
			}
		}
		return ""
	}
	for _, s := range syms {
		switch {
		case s.Name == "gw_main" && elf.ST_TYPE(s.Info) == elf.STT_FUNC:
			c.Entry = uint32(s.Value)
		case s.Name == "__init_array_start":
			c.InitArray = uint32(s.Value)
		case s.Name == "__init_array_end":
			c.InitCount = uint32(s.Value)
		case s.Name == "__text_end":
			c.Text = uint32(s.Value)
		}
		if elf.ST_TYPE(s.Info) == elf.STT_FUNC && s.Section != elf.SHN_UNDEF {
			c.Symbols = append(c.Symbols, s.Name)
		}
	}
	if c.Entry == 0 {
		return nil, fmt.Errorf("%s has no gw_main", path)
	}
	if c.Text == 0 {
		return nil, fmt.Errorf("%s has no __text_end; link it with the SDK's linker script", path)
	}
	c.InitCount = (c.InitCount - c.InitArray) / word

	// Relocation entries: REL (8 bytes) for armv7em-dp, RELA (24 bytes) for aarch64.
	relType, relSize := elf.SHT_REL, 8
	if word == 8 {
		relType, relSize = elf.SHT_RELA, 24
	}
	for _, rs := range f.Sections {
		if rs.Type != relType {
			continue
		}
		if int(rs.Info) >= len(f.Sections) || f.Sections[rs.Info].Flags&elf.SHF_ALLOC == 0 {
			continue // sections that are not loaded on the device, such as debug information
		}
		data, err := rs.Data()
		if err != nil {
			return nil, err
		}
		for i := 0; i+relSize <= len(data); i += relSize {
			var off uint32
			var symIdx int
			var relative, absolute bool
			var name string
			if word == 8 {
				off = uint32(binary.LittleEndian.Uint64(data[i:]))
				info := binary.LittleEndian.Uint64(data[i+8:])
				typ := elf.R_AARCH64(info & 0xFFFFFFFF)
				symIdx = int(info >> 32)
				relative, absolute, name = aarch64Relative[typ], typ == elf.R_AARCH64_ABS64, typ.String()
			} else {
				off = binary.LittleEndian.Uint32(data[i:])
				info := binary.LittleEndian.Uint32(data[i+4:])
				typ := elf.R_ARM(info & 0xFF)
				symIdx = int(info >> 8)
				relative, absolute, name = pcRelative[typ], typ == elf.R_ARM_ABS32 || typ == elf.R_ARM_TARGET1, typ.String()
			}
			if relative {
				continue
			}
			if absolute {
				// The address of an absolute symbol or an undefined (weak) symbol does not change with the load
				// address.
				if symIdx > 0 && symIdx <= len(syms) {
					sec := syms[symIdx-1].Section
					if sec == elf.SHN_ABS || sec == elf.SHN_UNDEF {
						continue
					}
				}
				if uint64(off)+uint64(word) > uint64(len(c.Image)) {
					return nil, fmt.Errorf("relocation at 0x%x is outside the loaded image", off)
				}
				c.Relocs = append(c.Relocs, off)
				continue
			}
			c.BadRelocs = append(c.BadRelocs, BadReloc{Type: name, Offset: off, Function: funcAt(off)})
		}
	}
	sort.Slice(c.Relocs, func(i, j int) bool { return c.Relocs[i] < c.Relocs[j] })
	return c, nil
}

// CodePausesOnWake (LOADER_CODE_PAUSES_ON_WAKE in firmware/runtime/loader.h): the game handles GW_EVENT_RESUME and
// shows its own pause after waking.
const CodePausesOnWake = 1

// Bytes returns the content of the code section: the gwp_code description followed by the code and data.
func (c *Code) Bytes() []byte {
	out := make([]byte, 32, 32+len(c.Image))
	le := binary.LittleEndian
	le.PutUint32(out[0:], c.Entry)
	le.PutUint32(out[4:], uint32(len(c.Image)))
	le.PutUint32(out[8:], c.BSS)
	le.PutUint32(out[12:], c.InitArray)
	le.PutUint32(out[16:], c.InitCount)
	le.PutUint32(out[20:], c.Text)
	le.PutUint32(out[24:], c.Flags)
	return append(out, c.Image...)
}

// RelocBytes returns the content of the relocation table section.
func (c *Code) RelocBytes() []byte {
	out := make([]byte, 4*len(c.Relocs))
	for i, r := range c.Relocs {
		binary.LittleEndian.PutUint32(out[4*i:], r)
	}
	return out
}
