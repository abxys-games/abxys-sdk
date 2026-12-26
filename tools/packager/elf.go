// Package packager 把游戏的 ELF 转成 .gwp 的代码段和重定位表，并读写 .gwp 文件（格式见 sdk/include/gw/gwp.h）。
package packager

import (
	"debug/elf"
	"encoding/binary"
	"fmt"
	"sort"
)

// Code 是从 ELF 提取出的、可以直接装进游戏包的代码段。
type Code struct {
	Profile   uint32   // 架构档案（ProfileARMv7EMDP 或 ProfileAArch64）
	Image     []byte   // 链接到 0 地址的代码和数据
	BSS       uint32   // Image 之后需要清零的字节数
	Entry     uint32   // gw_main 的偏移（Thumb 最低位为 1）
	InitArray uint32   // .init_array 的偏移
	InitCount uint32   // .init_array 的条目数
	Text      uint32   // 最前面这么多字节是指令，其余是数据
	Relocs    []uint32 // 需要加上加载基址的字（armv7em-dp 是 32 位，aarch64 是 64 位）的偏移，升序

	BadRelocs []BadReloc // 不支持的绝对重定位
	Symbols   []string   // 全部已定义的函数名（给 gw validate 查系统数学库）
}

// BadReloc 是一处不支持的重定位。
type BadReloc struct {
	Type     string
	Offset   uint32
	Function string // 所在的函数，找不到时为空
}

// 不需要处理的重定位：相对寻址的跳转、调用、取址，加载到哪里都不变。
var pcRelative = map[elf.R_ARM]bool{
	elf.R_ARM_NONE: true, elf.R_ARM_REL32: true, elf.R_ARM_THM_PC22: true, elf.R_ARM_THM_PC8: true,
	elf.R_ARM_CALL: true, elf.R_ARM_JUMP24: true, elf.R_ARM_THM_JUMP24: true, elf.R_ARM_V4BX: true,
	elf.R_ARM_PREL31: true, elf.R_ARM_MOVW_PREL_NC: true, elf.R_ARM_MOVT_PREL: true,
	elf.R_ARM_THM_MOVW_PREL_NC: true, elf.R_ARM_THM_MOVT_PREL: true, elf.R_ARM_THM_JUMP19: true,
	elf.R_ARM_THM_ALU_PREL_11_0: true, elf.R_ARM_THM_PC12: true, elf.R_ARM_THM_JUMP11: true,
	elf.R_ARM_THM_JUMP8: true,
}

// AArch64 不需要处理的重定位：相对 PC 的跳转和取址，以及按页寻址（ADRP 加页内偏移）。
// 按页寻址要求加载基址按 4KB 对齐，由加载器保证。
var aarch64Relative = map[elf.R_AARCH64]bool{
	elf.R_AARCH64_NONE: true, elf.R_AARCH64_PREL64: true, elf.R_AARCH64_PREL32: true, elf.R_AARCH64_PREL16: true,
	elf.R_AARCH64_LD_PREL_LO19: true, elf.R_AARCH64_ADR_PREL_LO21: true,
	elf.R_AARCH64_ADR_PREL_PG_HI21: true, elf.R_AARCH64_ADR_PREL_PG_HI21_NC: true,
	elf.R_AARCH64_ADD_ABS_LO12_NC: true, elf.R_AARCH64_LDST8_ABS_LO12_NC: true, elf.R_AARCH64_LDST16_ABS_LO12_NC: true,
	elf.R_AARCH64_LDST32_ABS_LO12_NC: true, elf.R_AARCH64_LDST64_ABS_LO12_NC: true, elf.R_AARCH64_LDST128_ABS_LO12_NC: true,
	elf.R_AARCH64_TSTBR14: true, elf.R_AARCH64_CONDBR19: true, elf.R_AARCH64_JUMP26: true, elf.R_AARCH64_CALL26: true,
}

// Convert 读游戏的 ELF（链接到 0、带 --emit-relocs），提取代码段和重定位表。
func Convert(path string) (*Code, error) {
	f, err := elf.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	c := &Code{}
	word := uint32(4) // 地址的字节数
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

	// 重定位项：armv7em-dp 是 REL（8 字节），aarch64 是 RELA（24 字节）。
	relType, relSize := elf.SHT_REL, 8
	if word == 8 {
		relType, relSize = elf.SHT_RELA, 24
	}
	for _, rs := range f.Sections {
		if rs.Type != relType {
			continue
		}
		if int(rs.Info) >= len(f.Sections) || f.Sections[rs.Info].Flags&elf.SHF_ALLOC == 0 {
			continue // 调试信息等不装进设备的段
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
				// 指向绝对符号或未定义（弱）符号的地址不随加载位置变化。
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

// Bytes 返回代码段的内容：gwp_code 描述加代码和数据。
func (c *Code) Bytes() []byte {
	out := make([]byte, 32, 32+len(c.Image))
	le := binary.LittleEndian
	le.PutUint32(out[0:], c.Entry)
	le.PutUint32(out[4:], uint32(len(c.Image)))
	le.PutUint32(out[8:], c.BSS)
	le.PutUint32(out[12:], c.InitArray)
	le.PutUint32(out[16:], c.InitCount)
	le.PutUint32(out[20:], c.Text)
	return append(out, c.Image...)
}

// RelocBytes 返回重定位表段的内容。
func (c *Code) RelocBytes() []byte {
	out := make([]byte, 4*len(c.Relocs))
	for i, r := range c.Relocs {
		binary.LittleEndian.PutUint32(out[4*i:], r)
	}
	return out
}
