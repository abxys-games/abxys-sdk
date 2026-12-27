package main

// gw crash symbolizes a crash report that a device wrote under /system/crash/ (see
// platforms/gnw-zelda/port/crash.c for the format). An address in the game has the load address subtracted and
// is looked up in the ELF file of the game (build/arm/game.elf) for its function and line. With --firmware,
// addresses in the firmware are looked up in the firmware ELF. Words on the stack that point into code are
// listed as possible callers.
// Reports from the gwgo system (platforms/rg34xx/port/system.c) are for AArch64: the exception is the name of a
// signal or watchdog, the registers include x0–x3 and fault, addresses are 64-bit, and build/aarch64/game.elf
// is used for the lookup.

import (
	"bufio"
	"bytes"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

type crashFrame struct {
	Addr     string `json:"addr"`
	In       string `json:"in"`               // game, firmware or unknown
	Offset   string `json:"offset,omitempty"` // for an address in the game: the offset from the load address, which is the address in game.elf
	Function string `json:"function,omitempty"`
	Location string `json:"location,omitempty"` // file:line
}

type crashResult struct {
	File      string            `json:"file"`
	Game      string            `json:"game"`
	Exception string            `json:"exception"`
	Causes    []string          `json:"causes"` // causes decoded from CFSR and HFSR
	PC        crashFrame        `json:"pc"`
	LR        crashFrame        `json:"lr"`
	Calls     []crashFrame      `json:"calls"` // words on the stack that point into code, most recent first
	Registers map[string]string `json:"registers"`
}

// Meaning of the bits in CFSR (ARMv7-M Architecture Reference Manual, B3.2.15).
var cfsrBits = []struct {
	bit  uint
	text string
}{
	{0, "MemManage: instruction fetch from a no-access or non-executable address"},
	{1, "MemManage: data access violation (address in mmfar)"},
	{3, "MemManage: fault while popping the exception frame"},
	{4, "MemManage: fault while pushing the exception frame (stack overflow?)"},
	{5, "MemManage: fault during floating-point lazy state preservation"},
	{8, "BusFault: instruction fetch error"},
	{9, "BusFault: precise data access error (address in bfar)"},
	{10, "BusFault: imprecise data access error"},
	{11, "BusFault: fault while popping the exception frame"},
	{12, "BusFault: fault while pushing the exception frame"},
	{13, "BusFault: fault during floating-point lazy state preservation"},
	{16, "UsageFault: undefined instruction"},
	{17, "UsageFault: invalid state (branch to an address without the Thumb bit?)"},
	{18, "UsageFault: invalid PC load on exception return"},
	{19, "UsageFault: coprocessor access (FPU not enabled?)"},
	{24, "UsageFault: unaligned access"},
	{25, "UsageFault: division by zero"},
}

func parseCrash(data []byte) (fields map[string]string, stack []uint32, err error) {
	fields = map[string]string{}
	sc := bufio.NewScanner(bytes.NewReader(data))
	first := true
	for sc.Scan() {
		k, v, _ := strings.Cut(strings.TrimSpace(sc.Text()), " ")
		if first {
			if k != "gwgo-crash" {
				return nil, nil, fmt.Errorf("not a gwgo crash report (first line %q)", sc.Text())
			}
			first = false
			continue
		}
		if k == "stack" {
			n, err := strconv.ParseUint(v, 0, 32)
			if err != nil {
				return nil, nil, fmt.Errorf("bad stack word %q", v)
			}
			stack = append(stack, uint32(n))
		} else if k != "" {
			fields[k] = v
		}
	}
	if first {
		return nil, nil, fmt.Errorf("empty crash report")
	}
	return fields, stack, nil
}

func hexField(fields map[string]string, k string) uint32 {
	n, _ := strconv.ParseUint(fields[k], 0, 32)
	return uint32(n)
}

// addr2line looks up a list of addresses at once and returns the function name and location of each.
func addr2line(elf string, addrs []uint32) ([][2]string, error) {
	if len(addrs) == 0 {
		return nil, nil
	}
	tool := filepath.Join(toolchain.ArmBin(), "arm-none-eabi-addr2line")
	args := []string{"-f", "-e", elf}
	for _, a := range addrs {
		args = append(args, fmt.Sprintf("0x%x", a))
	}
	out, err := exec.Command(tool, args...).Output()
	if err != nil {
		return nil, fmt.Errorf("arm-none-eabi-addr2line: %v", err)
	}
	lines := strings.Split(strings.TrimRight(string(out), "\n"), "\n")
	if len(lines) != 2*len(addrs) {
		return nil, fmt.Errorf("arm-none-eabi-addr2line: unexpected output")
	}
	res := make([][2]string, len(addrs))
	for i := range addrs {
		res[i] = [2]string{lines[2*i], lines[2*i+1]}
	}
	return res, nil
}

func cmdCrash(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("crash")
	firmware := fs.String("firmware", "", "firmware ELF for addresses outside the game; default $GWGO_FIRMWARE")
	pos, code, done := parseArgs(fs, "crash", args, 2, stdout, stderr)
	if done {
		return code
	}
	out := newOutput("crash")
	res := &crashResult{Causes: []string{}, Calls: []crashFrame{}, Registers: map[string]string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			if res.Exception == "" {
				return
			}
			fmt.Fprintf(w, "%s in %s\n", res.Exception, res.Game)
			for _, c := range res.Causes {
				fmt.Fprintf(w, "  %s\n", c)
			}
			for _, f := range append([]crashFrame{res.PC, res.LR}, res.Calls...) {
				fmt.Fprintf(w, "  %s %-8s %s %s\n", f.Addr, f.In, f.Function, f.Location)
			}
		})
	}
	if len(pos) == 0 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "no crash report given",
			Fix: "gw crash CRASH.txt [GAME_DIR] (the device writes /system/crash/crash-NNNN.txt)"})
		return finish()
	}
	res.File = pos[0]
	dir := "."
	if len(pos) == 2 {
		dir = pos[1]
	}
	data, err := os.ReadFile(res.File)
	var fields map[string]string
	var stack []uint32
	if err == nil {
		fields, stack, err = parseCrash(data)
	}
	if err != nil {
		out.fail(exitFailed, problem{Code: "crash.bad_file", Message: err.Error()})
		return finish()
	}
	res.Game, res.Exception = fields["game"], fields["exception"]
	for k, v := range fields {
		if k != "game" && k != "exception" {
			res.Registers[k] = v
		}
	}
	if _, ok := fields["x0"]; ok || strings.HasPrefix(res.Exception, "SIG") || res.Exception == "watchdog" {
		crashAarch64(dir, fields, res, out)
		return finish()
	}
	cfsr, hfsr := hexField(fields, "cfsr"), hexField(fields, "hfsr")
	for _, b := range cfsrBits {
		if cfsr&(1<<b.bit) != 0 {
			res.Causes = append(res.Causes, b.text)
		}
	}
	if hfsr&(1<<30) != 0 {
		res.Causes = append(res.Causes, "HardFault: escalated from a configurable fault")
	}
	if res.Exception == "GameKey" {
		res.Causes = append(res.Causes, "GAME was held for 3 seconds: the program was stuck at pc")
	}

	base, size := hexField(fields, "base"), hexField(fields, "size")
	inGame := func(a uint32) bool { return res.Game != "-" && size != 0 && a >= base && a-base < size }
	inFirmware := func(a uint32) bool {
		return (a >= 0x08100000 && a < 0x08140000) || (a >= 0x400 && a < 0x10000) // bank2 or ITCM
	}
	// Words on the stack that look like return addresses: Thumb code addresses have the lowest bit set.
	pc, lr := hexField(fields, "pc"), hexField(fields, "lr")
	addrs := []uint32{pc, lr}
	for _, w := range stack {
		if w&1 == 1 && (inGame(w) || inFirmware(w)) {
			addrs = append(addrs, w)
		}
	}
	gameELF := filepath.Join(dir, "build", "arm", "game.elf")
	if res.Game != "-" {
		if _, err := os.Stat(gameELF); err != nil {
			if _, p := loadManifest(dir); p == nil {
				if _, _, p := buildArm(dir); p != nil {
					out.fail(exitFailed, *p)
					return finish()
				}
			}
		}
	}
	fwELF := *firmware
	if fwELF == "" {
		fwELF = os.Getenv("GWGO_FIRMWARE")
	}
	var gameAddrs, fwAddrs []uint32
	for _, a := range addrs {
		a &^= 1
		if inGame(a) {
			gameAddrs = append(gameAddrs, a-base)
		} else if inFirmware(a) {
			fwAddrs = append(fwAddrs, a)
		}
	}
	lookup := func(elf string, as []uint32) map[uint32][2]string {
		m := map[uint32][2]string{}
		if elf == "" || len(as) == 0 {
			return m
		}
		if _, err := os.Stat(elf); err != nil {
			return m
		}
		r, err := addr2line(elf, as)
		if err != nil {
			out.fail(exitInternal, problem{Code: "crash.addr2line", Message: err.Error(), Fix: "run tools/setup-toolchain.sh (see gw doctor)"})
			return m
		}
		for i, a := range as {
			m[a] = r[i]
		}
		return m
	}
	gameSyms, fwSyms := lookup(gameELF, gameAddrs), lookup(fwELF, fwAddrs)
	frame := func(a uint32) crashFrame {
		f := crashFrame{Addr: fmt.Sprintf("0x%08x", a), In: "unknown"}
		a &^= 1
		var sym [2]string
		if inGame(a) {
			f.In, f.Offset, sym = "game", fmt.Sprintf("0x%x", a-base), gameSyms[a-base]
		} else if inFirmware(a) {
			f.In, sym = "firmware", fwSyms[a]
		}
		if sym[0] != "" && sym[0] != "??" {
			f.Function = sym[0]
		}
		if sym[1] != "" && !strings.HasPrefix(sym[1], "??") {
			f.Location = sym[1]
		}
		return f
	}
	res.PC, res.LR = frame(pc), frame(lr)
	for _, a := range addrs[2:] {
		res.Calls = append(res.Calls, frame(a))
	}
	return finish()
}

func hexField64(fields map[string]string, k string) uint64 {
	n, _ := strconv.ParseUint(fields[k], 0, 64)
	return n
}

// crashAarch64 symbolizes a report from the gwgo system: if pc and lr are in the game, the load address is
// subtracted and they are looked up in the aarch64 ELF of the game.
func crashAarch64(dir string, fields map[string]string, res *crashResult, out *output) {
	switch {
	case res.Exception == "watchdog":
		res.Causes = append(res.Causes, "the main loop made no progress for 8 seconds: the program was stuck at pc")
	case res.Exception == "SIGSEGV" || res.Exception == "SIGBUS":
		res.Causes = append(res.Causes, fmt.Sprintf("invalid memory access at %s", fields["fault"]))
	}
	base, size := hexField64(fields, "base"), hexField64(fields, "size")
	inGame := func(a uint64) bool { return res.Game != "-" && size != 0 && a >= base && a-base < size }
	pc, lr := hexField64(fields, "pc"), hexField64(fields, "lr")
	var offsets []uint64
	for _, a := range []uint64{pc, lr} {
		if inGame(a) {
			offsets = append(offsets, a-base)
		}
	}
	syms := map[uint64][2]string{}
	if len(offsets) > 0 {
		elf, _, p := buildDevice(dir, deviceTargets["aarch64"])
		if p != nil {
			out.fail(exitFailed, *p)
			return
		}
		tool := filepath.Join(toolchain.GnuBin("aarch64-none-elf"), "aarch64-none-elf-addr2line")
		args := []string{"-f", "-e", elf}
		for _, o := range offsets {
			args = append(args, fmt.Sprintf("0x%x", o))
		}
		b, err := exec.Command(tool, args...).Output()
		lines := strings.Split(strings.TrimRight(string(b), "\n"), "\n")
		if err != nil || len(lines) != 2*len(offsets) {
			out.fail(exitInternal, problem{Code: "crash.addr2line", Message: fmt.Sprintf("aarch64-none-elf-addr2line: %v", err),
				Fix: "run tools/setup-toolchain.sh aarch64-none-elf"})
			return
		}
		for i, o := range offsets {
			syms[o] = [2]string{lines[2*i], lines[2*i+1]}
		}
	}
	frame := func(a uint64) crashFrame {
		f := crashFrame{Addr: fmt.Sprintf("0x%x", a), In: "unknown"}
		if inGame(a) {
			sym := syms[a-base]
			f.In, f.Offset = "game", fmt.Sprintf("0x%x", a-base)
			if sym[0] != "" && sym[0] != "??" {
				f.Function = sym[0]
			}
			if sym[1] != "" && !strings.HasPrefix(sym[1], "??") {
				f.Location = sym[1]
			}
		}
		return f
	}
	res.PC, res.LR = frame(pc), frame(lr)
}
