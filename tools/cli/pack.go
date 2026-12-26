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
	Devices []packVariant `json:"devices,omitempty"` // G&W 版的包（兼容 G&W 的游戏才有）
	Source  string        `json:"source,omitempty"`  // --source 写出的源码包
}

// packVariant 是给一款设备的游戏包（现在只有 G&W 版）。
type packVariant struct {
	Device string `json:"device"`
	Output string `json:"output"`
	Size   int    `json:"size"`
}

// gnwModel 是 G&W 的设备描述。
const gnwModel = "gnw-zelda"

// devicePackPath 是给一款设备的游戏包的文件名：通用的包名后面加 @设备 id，例如 build/stackfall@gnw-zelda.gwp。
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
	// 兼容 G&W 的现代档游戏另有一个 G&W 版：只带 G&W 的代码和经典档素材，通用的包不再带它们（见 docs/game-package.md）。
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
	// 源码包：和 gw publish 附的是同一份（remix.go 的 packSource），官方游戏的发布工具用它。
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

// packProject 校验游戏并生成游戏包的内容，返回内容和资源数；失败时问题记在 out 里，返回 nil。
// game.json 的 targets 里每个架构档案各一份代码段和重定位表。兼容 G&W 的现代档游戏另有一份经典档格式的素材，
// G&W 按经典档运行它时用。device 是包给哪款设备："" 是通用的包（像素、高清和原生都在里面）；
// 兼容 G&W 的现代档游戏，给 G&W（gnwModel）的包是 G&W 版：只有 armv7em-dp 的代码、小封面和经典档格式的素材，
// G&W 的固件按经典档运行它；通用的包不带 G&W 的代码和经典档素材（见 docs/game-package.md）。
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
		cover2x = nil // G&W 的屏幕是 1 倍密度，用不上大封面
	}
	var sections []packager.Section
	for _, name := range v.m.Targets {
		if split && (name == "armv7em-dp") != gnw {
			continue
		}
		c, t := v.code[name], deviceTargets[name]
		sections = append(sections,
			packager.Section{Type: packager.SectionCode, Profile: t.profile, Data: c.Bytes(), MemSize: uint32(len(c.Image)) + c.BSS},
			packager.Section{Type: packager.SectionReloc, Profile: t.profile, Data: c.RelocBytes()})
	}
	// 封面和资源各档案共用，放在最后。大封面是可选的段，旧系统不认识它，会忽略。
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
	// 画面段：做了高清或原生才有。旧系统不认识它，只用像素一层。G&W 版只有像素一层。
	hd, ratios := v.m.screenLayers()
	var flags uint32
	if hd {
		flags = packager.ScreensHD
	}
	flags |= ratios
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
	// 签名段的占位总在最后：平台发布时就地签名，包的其余字节不变（见 packager/sign.go）。
	sections = append(sections, packager.Section{Type: packager.SectionSignature, Profile: packager.ProfileAny, Data: packager.SignaturePlaceholder()})
	header := v.header
	if gnw {
		header.HeapSize = v.m.heapFor("classic") // G&W 版的堆（memory.gnw_heap）
	}
	data, err := packager.Write(header, sections)
	if err != nil {
		out.fail(exitInternal, problem{Code: "internal.pack", Message: err.Error()})
		return nil, 0
	}
	return data, assets
}

// coverPixels 返回封面的 RGB565 原始像素：128×128 的一份，和可选的 256×256 的一份。
// game.json 的封面是 256×256 时两份都有，小的由大的每 2×2 个像素取平均得到；是 128×128 时只有小的；
// 没有指定封面时生成一张颜色由游戏 id 决定的纯色封面（只有小的，纯色放大不损失什么）。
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
