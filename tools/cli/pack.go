package main

import (
	"encoding/binary"
	"fmt"
	"hash/crc32"
	"image/color"
	"image/png"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/abxys-games/abxys-sdk/internal/fb"
	"github.com/abxys-games/abxys-sdk/tools/packager"
)

type packResult struct {
	validateResult
	Output  string        `json:"output"`
	Size    int           `json:"size"`
	Assets  int           `json:"assets"`
	Devices []packVariant `json:"devices,omitempty"` // package of the G&W version (only for games compatible with G&W)
	Source  string        `json:"source,omitempty"`  // source archive written by --source
}

// packVariant is a game package for one device (currently only the G&W version).
type packVariant struct {
	Device string `json:"device"`
	Output string `json:"output"`
	Size   int    `json:"size"`
}

// gnwModel is the device description of the G&W.
const gnwModel = "gnw-zelda"

// devicePackPath is the file name of the game package for one device: @ and the device id are added to the name
// of the universal package, for example build/stackfall@gnw-zelda.gwp.
func devicePackPath(path, device string) string {
	return strings.TrimSuffix(path, ".gwp") + "@" + device + ".gwp"
}

func cmdPack(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("pack")
	output := fs.String("o", "", "output file (default build/<directory name>.gwp)")
	source := fs.String("source", "", "also write the game's source as a .tar.gz, the one 'gw publish' attaches, to this file")
	pos, code, done := parseArgs(fs, "pack", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("pack")
	res := &packResult{validateResult: validateResult{Project: dir}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			printValidate(w, out, &res.validateResult)
			if res.Output != "" {
				fmt.Fprintf(w, "wrote %s (%d bytes, %d assets)\n", res.Output, res.Size, res.Assets)
			}
			for _, v := range res.Devices {
				fmt.Fprintf(w, "wrote %s for %s (%d bytes)\n", v.Output, v.Device, v.Size)
			}
			if res.Source != "" {
				fmt.Fprintf(w, "wrote the source to %s\n", res.Source)
			}
		})
	}
	data, assets := packProject(dir, "", out, &res.validateResult)
	if data == nil {
		return finish()
	}
	res.Assets = assets
	if *output == "" {
		abs, _ := filepath.Abs(dir)
		*output = filepath.Join(dir, "build", filepath.Base(abs)+".gwp")
	}
	write := func(path string, data []byte) bool {
		err := os.MkdirAll(filepath.Dir(path), 0o755)
		if err == nil {
			err = os.WriteFile(path, data, 0o644)
		}
		if err != nil {
			out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
		}
		return err == nil
	}
	if !write(*output, data) {
		return finish()
	}
	res.Output, res.Size = *output, len(data)
	m, p := loadManifest(dir)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	// A modern game compatible with G&W also has a G&W version, with only the G&W code and the classic assets.
	// The universal package does not have them (see docs/game-package.md).
	var devices []string
	if m.gnwCompatible() {
		devices = append(devices, gnwModel)
	}
	for _, dev := range devices {
		data, _ := packProject(dir, dev, out, &validateResult{})
		if data == nil {
			return finish()
		}
		path := devicePackPath(*output, dev)
		if !write(path, data) {
			return finish()
		}
		res.Devices = append(res.Devices, packVariant{Device: dev, Output: path, Size: len(data)})
	}
	// Source archive: the same one that gw publish attaches (packSource in remix.go). The release tool for
	// official games uses it.
	if *source != "" {
		tgz, _, p := packSource(dir, m)
		if p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		if !write(*source, tgz) {
			return finish()
		}
		res.Source = *source
	}
	return finish()
}

// packProject validates the game and builds the content of its package. It returns the content and the number
// of assets; on failure it records the problems in out and returns nil.
// Each architecture profile in targets of game.json has its own code section and relocation table. device is
// the device that the package is for: "" is the universal package (with pixel, hd and native). For a modern
// game compatible with G&W, the package for the G&W (gnwModel) is the G&W version: only the armv7em-dp code,
// the small cover and the assets in classic format, which the G&W firmware runs in the classic profile. The
// universal package then has neither the G&W code nor the classic assets (see docs/game-package.md).
func packProject(dir, device string, out *output, res *validateResult) ([]byte, int) {
	v := validateProject(dir, out, res)
	if v == nil || !out.OK {
		return nil, 0
	}
	split := v.m.gnwCompatible()
	gnw := split && device == gnwModel
	cover, cover2x, err := coverPixels(dir, v.m)
	if err != nil {
		out.fail(exitFailed, problem{Code: "validate.cover", Message: err.Error()})
		return nil, 0
	}
	if gnw {
		cover2x = nil // the G&W has a 1x screen and does not need the large cover
	}
	var sections []packager.Section
	pauses := pausesOnWake(dir)
	for _, name := range v.m.Targets {
		if split && (name == "armv7em-dp") != gnw {
			continue
		}
		c, t := v.code[name], deviceTargets[name]
		if pauses {
			c.Flags |= packager.CodePausesOnWake
		}
		sections = append(sections,
			packager.Section{Type: packager.SectionCode, Profile: t.profile, Data: c.Bytes(), MemSize: uint32(len(c.Image)) + c.BSS},
			packager.Section{Type: packager.SectionReloc, Profile: t.profile, Data: c.RelocBytes()})
	}
	// The cover and assets are shared by all profiles and come last. The large cover is an optional section;
	// older systems do not know it and ignore it.
	sections = append(sections, packager.Section{Type: packager.SectionCover, Profile: packager.ProfileAny, Data: cover})
	if cover2x != nil {
		sections = append(sections, packager.Section{Type: packager.SectionCover2x, Profile: packager.ProfileAny, Data: cover2x})
	}
	assetType, assetTier := uint32(packager.SectionAssets), v.m.Tier
	if gnw {
		assetType, assetTier = packager.SectionAssetsClassic, "classic"
	}
	assetBlob, p := buildAssetsBlob(dir, assetTier)
	if p != nil {
		out.fail(exitFailed, *p)
		return nil, 0
	}
	assets := int(binary.LittleEndian.Uint32(assetBlob[4:]))
	sections = append(sections, packager.Section{Type: assetType, Profile: packager.ProfileAny, Data: assetBlob})
	// Screens section: only if the game has hd or native. Older systems do not know it and use only the pixel
	// mode. The G&W version has only the pixel mode.
	hd, ratios := v.m.screenLayers()
	var flags uint32
	if hd {
		flags = packager.ScreensHD
	}
	flags |= ratios
	if v.m.HDOnly {
		flags |= packager.ScreensHDOnly
	}
	if flags != 0 && !gnw {
		sections = append(sections, packager.Section{Type: packager.SectionScreens, Profile: packager.ProfileAny,
			Data: packager.ScreensBytes(flags)})
	}
	if v.m.NameZh != "" {
		sections = append(sections, packager.Section{Type: packager.SectionNameZh, Profile: packager.ProfileAny, Data: append([]byte(v.m.NameZh), 0)})
	}
	if v.m.Records != nil {
		sections = append(sections, packager.Section{Type: packager.SectionRecords, Profile: packager.ProfileAny, Data: v.m.Records.bytes()})
	}
	if v.m.Netplay != nil {
		sections = append(sections, packager.Section{Type: packager.SectionNetplay, Profile: packager.ProfileAny, Data: v.m.Netplay.bytes()})
	}
	// The placeholder of the signature section is always last: the platform signs it in place on release and
	// the other bytes of the package do not change (see packager/sign.go).
	sections = append(sections, packager.Section{Type: packager.SectionSignature, Profile: packager.ProfileAny, Data: packager.SignaturePlaceholder()})
	header := v.header
	if gnw {
		header.HeapSize = v.m.heapFor("classic") // heap of the G&W version (memory.gnw_heap)
	}
	// Only modern handhelds take a package with digests. The G&W does not check signatures, and it shares the
	// package of a classic game with them.
	write := packager.WriteDigests
	if v.m.Tier == "classic" || gnw {
		write = packager.Write
	}
	data, err := write(header, sections)
	if err != nil {
		out.fail(exitInternal, problem{Code: "internal.pack", Message: err.Error()})
		return nil, 0
	}
	return data, assets
}

// coverPixels returns the raw RGB565 pixels of the cover: one of 128×128 and an optional one of 256×256.
// If the cover in game.json is 256×256, both are returned, and each pixel of the small one is the average of
// 2×2 pixels of the large one. If it is 128×128, only the small one is returned. Without a cover, a plain one
// is generated (a solid color derived from the game id, with a white border), in the small size only, because
// enlarging it loses nothing.
func coverPixels(dir string, m *manifest) (small, large []byte, err error) {
	if m.Cover != "" {
		path := filepath.Join(dir, m.Cover)
		in, err := os.Open(path)
		if err != nil {
			return nil, nil, err
		}
		defer in.Close()
		img, err := png.Decode(in)
		if err != nil {
			return nil, nil, fmt.Errorf("%s: %w", path, err)
		}
		if img.Bounds().Dx() != packager.Cover2xWidth {
			return fb.FromImage(img).Raw565(), nil, nil
		}
		b := img.Bounds()
		half := &fb.Frame{W: packager.CoverWidth, H: packager.CoverHeight, Pix: make([]uint32, packager.CoverWidth*packager.CoverHeight)}
		for y := 0; y < half.H; y++ {
			for x := 0; x < half.W; x++ {
				var sum [3]uint32
				for i := 0; i < 4; i++ {
					c := color.NRGBAModel.Convert(img.At(b.Min.X+2*x+i%2, b.Min.Y+2*y+i/2)).(color.NRGBA)
					sum[0], sum[1], sum[2] = sum[0]+uint32(c.R), sum[1]+uint32(c.G), sum[2]+uint32(c.B)
				}
				half.Pix[y*half.W+x] = fb.Pack(uint8((sum[0]+2)/4), uint8((sum[1]+2)/4), uint8((sum[2]+2)/4))
			}
		}
		return half.Raw565(), fb.FromImage(img).Raw565(), nil
	}
	h := crc32.ChecksumIEEE([]byte(m.ID))
	bg := fb.Pack(uint8(64+h%128), uint8(64+(h>>8)%128), uint8(64+(h>>16)%128))
	f := &fb.Frame{W: packager.CoverWidth, H: packager.CoverHeight, Pix: make([]uint32, packager.CoverWidth*packager.CoverHeight)}
	for i := range f.Pix {
		x, y := i%f.W, i/f.W
		if x < 4 || y < 4 || x >= f.W-4 || y >= f.H-4 {
			f.Pix[i] = 0xFFFFFF
		} else {
			f.Pix[i] = bg
		}
	}
	return f.Raw565(), nil, nil
}
