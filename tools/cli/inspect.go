package main

import (
	"crypto/ecdsa"
	"encoding/binary"
	"fmt"
	"io"
	"os"
	"sort"

	"github.com/abxys-games/abxys-sdk/tools/packager"
)

type inspectHeader struct {
	ABI     [2]uint16 `json:"abi"`
	ID      string    `json:"id"`
	Name    string    `json:"name"`
	Version string    `json:"version"`
	FPS     uint8     `json:"fps"`
	Tier    string    `json:"tier"` // "classic" or "modern"
	Width   uint16    `json:"width"`
	Height  uint16    `json:"height"`
	Buttons []string  `json:"buttons"`
	Heap    uint32    `json:"heap"`
	Stack   uint32    `json:"stack"`
}

type inspectSection struct {
	Type    string `json:"type"`
	Profile string `json:"profile"`
	Offset  uint32 `json:"offset"`
	Size    int    `json:"size"`
	CRC32   string `json:"crc32"`
	CRCOK   bool   `json:"crc_ok"`
	MemSize uint32 `json:"mem_size"`
}

type inspectCode struct {
	Entry       uint32 `json:"entry"`
	ImageSize   uint32 `json:"image_size"`
	BSSSize     uint32 `json:"bss_size"`
	InitCount   uint32 `json:"init_count"`
	TextSize    uint32 `json:"text_size"` // this many bytes at the beginning are instructions
	Relocations int    `json:"relocations"`
}

type inspectAsset struct {
	Name string `json:"name"`
	Type string `json:"type"`
	Size uint32 `json:"size"`
}

// inspectSignature is the result of checking the platform signature (see packager/sign.go).
type inspectSignature struct {
	Status string `json:"status"`
	KeyID  uint32 `json:"key_id"`
}

type inspectResult struct {
	File      string            `json:"file"`
	Size      int               `json:"size"`
	SHA256    string            `json:"sha256"` // what the list of ABXYS says, see packager.ListSHA256; "" for a bad file
	Header    *inspectHeader    `json:"header"`
	Signature *inspectSignature `json:"signature"`
	Sections  []inspectSection  `json:"sections"`
	Code      *inspectCode      `json:"code"`
	Assets    []inspectAsset    `json:"assets"`
}

var profileNames = map[uint32]string{packager.ProfileAny: "any", packager.ProfileARMv7EMDP: "armv7em-dp",
	packager.ProfileAArch64: "aarch64"}
var assetTypeNames = map[uint32]string{1: "image", 2: "palette", 3: "sound", 4: "data", 5: "map", 6: "font", 7: "smooth font"}

func cmdInspect(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("inspect")
	keyFile := fs.String("key", "", "check the signature with this ECDSA P-256 public key (PEM) instead of the built-in ABXYS keys")
	pos, code, done := parseArgs(fs, "inspect", args, 1, stdout, stderr)
	if done {
		return code
	}
	out := newOutput("inspect")
	res := &inspectResult{Sections: []inspectSection{}, Assets: []inspectAsset{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printInspect(w, res) })
	}
	if len(pos) != 1 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "gw inspect needs a .gwp file", Fix: "gw inspect build/game.gwp"})
		return finish()
	}
	res.File = pos[0]
	data, err := os.ReadFile(pos[0])
	if err != nil {
		out.fail(exitFailed, problem{Code: "inspect.unreadable", Message: err.Error()})
		return finish()
	}
	res.Size = len(data)
	h, secs, err := packager.Read(data)
	if err != nil {
		out.fail(exitFailed, problem{Code: "inspect.bad_file", Message: err.Error(), Fix: "rebuild the package with gw pack"})
		return finish()
	}
	ih := &inspectHeader{ABI: [2]uint16{h.ABIMajor, h.ABIMinor}, ID: h.ID, Name: h.Name,
		Version: fmt.Sprintf("%d.%d.%d", h.Version[0], h.Version[1], h.Version[2]), FPS: h.FPS,
		Tier: "classic", Width: h.Width, Height: h.Height, Buttons: []string{}, Heap: h.HeapSize, Stack: h.StackSize}
	if h.Tier == uint8(tierCode("modern")) {
		ih.Tier = "modern"
	}
	for _, b := range []string{"up", "down", "left", "right", "a", "b", "start", "select", "x", "y", "l1", "r1"} {
		if h.Buttons&buttonMasks[b] != 0 {
			ih.Buttons = append(ih.Buttons, b)
		}
	}
	res.Header = ih
	var keys map[uint32]*ecdsa.PublicKey
	if *keyFile != "" {
		key, err := packager.ReadPublicKey(*keyFile)
		if err != nil {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: err.Error(), Fix: "--key wants an ECDSA P-256 public key in PEM"})
			return finish()
		}
		keys = packager.AnyKeyID(key)
	}
	st, keyID, err := packager.Verify(data, keys)
	if keys == nil && st == packager.SigUnknownKey {
		for _, k := range []struct {
			keys   map[uint32]*ecdsa.PublicKey
			status packager.SignatureStatus
		}{{packager.PlayerKeys, packager.SigPlayer}, {packager.PersonalKeys, packager.SigPersonal}} {
			if s, id, e := packager.Verify(data, k.keys); s == packager.SigValid {
				st = k.status
			} else if s != packager.SigUnknownKey {
				st, keyID, err = s, id, e
			}
		}
	}
	res.Signature = &inspectSignature{Status: string(st), KeyID: keyID}
	if st == packager.SigInvalid {
		out.fail(exitFailed, problem{Code: "inspect.signature", Message: "bad signature: " + err.Error(),
			Fix: "download the package again; a package changed after signing cannot be repaired"})
	}
	if res.SHA256, err = packager.ListSHA256(data); err != nil {
		out.fail(exitFailed, problem{Code: "inspect.bad_file", Message: err.Error(), Fix: "rebuild the package with gw pack"})
	}
	if packager.HasDigests(data) {
		if bad, err := packager.CheckDigests(data); err == nil && len(bad) != 0 {
			out.fail(exitFailed, problem{Code: "inspect.digest",
				Message: fmt.Sprintf("%d blocks do not match their digests, the first at offset %d: the file is damaged", len(bad), bad[0]),
				Fix:     "download the package again, or rebuild it with gw pack"})
		}
	}
	le := binary.LittleEndian
	var codeProfile uint32
	for _, s := range secs {
		res.Sections = append(res.Sections, inspectSection{Type: SectionName(s.Type), Profile: profileNames[s.Profile],
			Offset: s.Offset, Size: len(s.Data), CRC32: fmt.Sprintf("0x%08x", s.CRC), CRCOK: s.CRCOK, MemSize: s.MemSize})
		if !s.CRCOK {
			out.fail(exitFailed, problem{Code: "inspect.crc", Message: fmt.Sprintf("%s section CRC mismatch: the file is damaged", SectionName(s.Type)),
				Fix: "rebuild the package with gw pack"})
			continue
		}
		switch s.Type {
		case packager.SectionCode:
			// Only the first code section (armv7em-dp) is summarized; for the code of other profiles see the
			// section list.
			if len(s.Data) >= 32 && res.Code == nil {
				codeProfile = s.Profile
				res.Code = &inspectCode{Entry: le.Uint32(s.Data), ImageSize: le.Uint32(s.Data[4:]), BSSSize: le.Uint32(s.Data[8:]),
					InitCount: le.Uint32(s.Data[16:]), TextSize: le.Uint32(s.Data[20:])}
			}
		case packager.SectionReloc:
			if res.Code != nil && s.Profile == codeProfile {
				res.Code.Relocations = len(s.Data) / 4
			}
		case packager.SectionAssets:
			if len(s.Data) >= 8 {
				n := le.Uint32(s.Data[4:])
				for i := uint32(0); i < n && 8+36*(i+1) <= uint32(len(s.Data)); i++ {
					e := s.Data[8+36*i:]
					name := e[:24]
					for j, c := range name {
						if c == 0 {
							name = name[:j]
							break
						}
					}
					res.Assets = append(res.Assets, inspectAsset{Name: string(name), Type: assetTypeNames[le.Uint32(e[24:])], Size: le.Uint32(e[32:])})
				}
			}
		}
	}
	sort.Slice(res.Assets, func(i, j int) bool { return res.Assets[i].Name < res.Assets[j].Name })
	return finish()
}

// SectionName returns the name of a section type.
func SectionName(t uint32) string {
	if n, ok := packager.SectionNames[t]; ok {
		return n
	}
	return fmt.Sprintf("unknown-%d", t)
}

func printInspect(w io.Writer, res *inspectResult) {
	if res.Header == nil {
		return
	}
	h := res.Header
	screen := fmt.Sprintf("%dx%d", h.Width, h.Height)
	if h.Width == 0 {
		screen = fmt.Sprintf("%d high, width from the screen", h.Height)
	}
	fmt.Fprintf(w, "%s %s (%s), ABI %d.%d, %s tier, %s @ %d fps, heap %d, stack %d\n", h.Name, h.Version, h.ID, h.ABI[0], h.ABI[1],
		h.Tier, screen, h.FPS, h.Heap, h.Stack)
	if s := res.Signature; s != nil {
		switch packager.SignatureStatus(s.Status) {
		case packager.SigValid:
			fmt.Fprintf(w, "  signed by ABXYS (key %d)\n", s.KeyID)
		case packager.SigPlayer:
			fmt.Fprintf(w, "  a player's game, reviewed and signed by ABXYS (key %d): runs only in the sandbox\n", s.KeyID)
		case packager.SigPersonal:
			fmt.Fprintf(w, "  a preview, signed with the personal key %d: not reviewed, runs only on its maker's handhelds\n", s.KeyID)
		case packager.SigUnknownKey:
			fmt.Fprintf(w, "  signed with unknown key %d\n", s.KeyID)
		case packager.SigInvalid:
			fmt.Fprintln(w, "  BAD SIGNATURE")
		default:
			fmt.Fprintln(w, "  not signed")
		}
	}
	if res.SHA256 != "" {
		fmt.Fprintf(w, "  sha256 %s\n", res.SHA256)
	}
	for _, s := range res.Sections {
		state := "ok"
		if !s.CRCOK {
			state = "CRC MISMATCH"
		}
		fmt.Fprintf(w, "  %-9s %-11s %7d bytes at %-7d %s\n", s.Type, s.Profile, s.Size, s.Offset, state)
	}
	if c := res.Code; c != nil {
		fmt.Fprintf(w, "  code: %d bytes + %d bss, %d relocations, entry 0x%x\n", c.ImageSize, c.BSSSize, c.Relocations, c.Entry)
	}
	for _, a := range res.Assets {
		fmt.Fprintf(w, "  asset %-24s %-7s %d bytes\n", a.Name, a.Type, a.Size)
	}
}
