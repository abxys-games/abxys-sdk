package assets

import (
	"bytes"
	"fmt"
	"image/png"
	"io/fs"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

// CompileDir 编译 dir 下的全部素材（含子目录），按文件类型处理：
//
//	*.txt           文本像素图：调色板、精灵、字体、地图（见 text.go；变宽和 Unicode 的字体见 font.go）
//	NAME.bdf        BDF 点阵字体，只留用到的字形（见 font.go）；NAME.chars 列出另外要保留的字符
//	NAME.sdkfont    随 SDK 提供的字体（内容是字体的名字，平滑字再加字号，见 font.go），另外附上它的许可证原文
//	NAME@SIZE.ttf   平滑字：TrueType 字体按字号 SIZE 画成 8 位覆盖率的字形（见 aafont.go），裁剪规则同 NAME.bdf
//	NAME@native.sdkfont、NAME@native@SIZE.ttf  原生模式的平滑字：字号按 480 行的原生画布，和高清的一样存轮廓、按本机倍数现画；
//	                经典档的资源段里是空的占位，句柄编号不变
//	NAME.png        PNG，自带调色板，按原图的颜色显示（经典档截成 RGB565；超过 255 种颜色时减色）；alpha 小于 128 的像素透明。
//	                NAME@WxH.png 按 W×H 切成多帧（从左到右、从上到下）
//	NAME@2x.png     高清图像，真彩色加 8 位 alpha（见 hdimage.go）；NAME@3x.png 同理，NAME@WxH@2x.png 切成多帧
//	NAME@native.png  原生模式的图像（见 nativeName）：按 480 行的原生画布画的高清图像，NAME@native@2x.png 是 2 倍的一份；
//	                NAME@WxH@native.png 切成多帧；经典档的资源段里是空的占位
//	NAME.sfx.json   音效参数（见 synth.go）
//	NAME.mml        音乐（见 mml.go）
//	NAME.wav        WAV 音效；NAME.music.wav 是音乐
//	其他文件         原样作为数据资源，名字保留扩展名
//
// 资源名是相对 dir 的路径（用 / 分隔）去掉上面的后缀，最长 23 字节。dir 不存在时返回空列表。
// tier 是游戏的档位：PNG 自带的调色板按它存（见 sdk/include/gw/gwa.h）。
// 输出只取决于文件内容、相对路径和档位，任何平台上都逐字节相同。
func CompileDir(dir string, tier Tier) ([]Asset, error) { return CompileDirDensities(dir, tier, 1) }

// CompileDirDensities 和 CompileDir 一样，平滑字另外画出 2 到 densities 倍的字形（做了高清的现代档游戏是 3）。
func CompileDirDensities(dir string, tier Tier, densities int) ([]Asset, error) {
	if _, err := os.Stat(dir); os.IsNotExist(err) {
		return nil, nil
	}
	var files []string
	err := filepath.WalkDir(dir, func(p string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if !d.IsDir() && !strings.HasPrefix(d.Name(), ".") {
			rel, _ := filepath.Rel(dir, p)
			files = append(files, filepath.ToSlash(rel))
		}
		return nil
	})
	if err != nil {
		return nil, err
	}
	sort.Strings(files)
	var out []Asset
	var blocks []*textBlock
	licenses := map[string]bool{}  // 用到的 SDK 字体要附带的许可证文件
	hd := map[string][]hdSource{}  // 高清图像：资源名（可以带 @WxH）→ 各种密度（见 hdimage.go）
	nat := map[string][]hdSource{} // 原生模式的图像：资源名（可以带 @WxH，不带 @native）→ 各种密度
	for _, rel := range files {
		data, err := os.ReadFile(filepath.Join(dir, filepath.FromSlash(rel)))
		if err != nil {
			return nil, err
		}
		if strings.HasSuffix(rel, ".png") {
			if n, d, ok := nativeName(strings.TrimSuffix(rel, ".png")); ok {
				img, err := decodeNRGBA(rel, data)
				if err != nil {
					return nil, err
				}
				nat[n] = append(nat[n], hdSource{rel: rel, density: d, img: img})
				continue
			}
			if n, d := hdName(strings.TrimSuffix(rel, ".png")); d > 0 {
				img, err := decodeNRGBA(rel, data)
				if err != nil {
					return nil, err
				}
				hd[n] = append(hd[n], hdSource{rel: rel, density: d, img: img})
				continue
			}
		}
		a, err := compileFile(dir, rel, data, &blocks, licenses, tier, densities)
		if err != nil {
			return nil, err
		}
		out = append(out, a...)
	}
	names := make([]string, 0, len(hd))
	for n := range hd {
		names = append(names, n)
	}
	sort.Strings(names)
	for _, n := range names {
		a, err := compileHD(n, hd[n], tier)
		if err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	names = names[:0]
	for n := range nat {
		names = append(names, n)
	}
	sort.Strings(names)
	for _, n := range names {
		a, err := nativeImage(n, nat[n], tier)
		if err != nil {
			return nil, err
		}
		out = append(out, a)
	}
	if len(licenses) > 0 {
		l, err := sdkFontLicenses(licenses)
		if err != nil {
			return nil, err
		}
		out = append(out, l)
	}
	text, err := compileText(blocks)
	if err != nil {
		return nil, err
	}
	out = append(out, text...)
	if err := applyMeta(out, blocks); err != nil {
		return nil, err
	}
	seen := map[string]bool{}
	for _, a := range out {
		if seen[a.Name] {
			return nil, &Error{dir, 0, fmt.Sprintf("two assets are named %q", a.Name)}
		}
		if len(a.Name) >= nameLen {
			return nil, &Error{dir, 0, fmt.Sprintf("asset name %q is longer than %d bytes", a.Name, nameLen-1)}
		}
		seen[a.Name] = true
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Name < out[j].Name })
	return out, nil
}

var frameSuffix = regexp.MustCompile(`@(\d+)x(\d+)$`)

func compileFile(assetDir, rel string, data []byte, blocks *[]*textBlock, licenses map[string]bool, tier Tier, densities int) ([]Asset, error) {
	dir, base := path.Split(rel)
	name := func(suffix string) string { return dir + strings.TrimSuffix(base, suffix) }
	// 只有图像和平滑字能是原生模式的：别的素材写了 @native 也不会只给原生用，报错免得以为生效了。
	for _, ext := range []string{".txt", ".bdf", ".sfx.json", ".mml", ".wav"} {
		if strings.HasSuffix(base, ext) && IsNative(name(ext)) {
			return nil, &Error{rel, 0, "only images (.png) and smooth fonts (.sdkfont, NAME@SIZE.ttf) can be for the native screen; drop the " + NativeSuffix}
		}
	}
	switch {
	case strings.HasSuffix(base, ".txt"):
		b, err := parseText(rel, data)
		if err != nil {
			return nil, err
		}
		*blocks = append(*blocks, b...)
		return nil, nil
	case strings.HasSuffix(base, ".png"):
		n := name(".png")
		img, err := png.Decode(bytes.NewReader(data))
		if err != nil {
			return nil, &Error{rel, 0, "cannot decode PNG: " + err.Error()}
		}
		b := img.Bounds()
		fw, fh := b.Dx(), b.Dy()
		if m := frameSuffix.FindStringSubmatch(n); m != nil {
			fw, _ = strconv.Atoi(m[1])
			fh, _ = strconv.Atoi(m[2])
			n = strings.TrimSuffix(n, m[0])
			if fw < 1 || fh < 1 || b.Dx()%fw != 0 || b.Dy()%fh != 0 {
				return nil, &Error{rel, 0, fmt.Sprintf("image is %dx%d, not a whole number of %dx%d frames", b.Dx(), b.Dy(), fw, fh)}
			}
		}
		// 整张图共用一个自带的调色板，再按帧切开（从左到右、从上到下）。
		all, colors := ownPalette(img, tier)
		var px []byte
		frames := 0
		for y := 0; y < b.Dy(); y += fh {
			for x := 0; x < b.Dx(); x += fw {
				for row := 0; row < fh; row++ {
					px = append(px, all[(y+row)*b.Dx()+x:(y+row)*b.Dx()+x+fw]...)
				}
				frames++
			}
		}
		enc, err := ImageOwnPalette(fw, fh, frames, px, colors, tier)
		if err != nil {
			return nil, &Error{rel, 0, err.Error()}
		}
		return []Asset{{Name: n, Type: TypeImage, Data: enc, Image: &ImageInfo{W: fw, H: fh, Frames: frames}}}, nil
	case strings.HasSuffix(base, ".sfx.json"):
		s, err := compileSFX(rel, data)
		if err != nil {
			return nil, err
		}
		return []Asset{{Name: name(".sfx.json"), Type: TypeSound, Data: EncodeSound(s, SoundSFX)}}, nil
	case strings.HasSuffix(base, ".mml"):
		s, loop, note, err := compileMML(rel, data)
		if err != nil {
			return nil, err
		}
		return []Asset{{Name: name(".mml"), Type: TypeSound, Data: EncodeSoundLoop(s, SoundMusic, loop), Note: note}}, nil
	case strings.HasSuffix(base, ".chars"):
		return nil, nil // BDF 字体要保留的字符，由 NAME.bdf 读
	case strings.HasSuffix(base, ".sdkfont"):
		n := name(".sdkfont")
		if IsNative(n) && tier != Modern { /* 原生模式的：经典档（G&W）用不到，放空的占位 */
			if f, ok := sdkFonts[strings.Fields(string(data) + " ")[0]]; ok { /* 许可证照样登记：两个资源段的资源一一对应 */
				for _, l := range f.licenses {
					licenses[l] = true
				}
			}
			return []Asset{{Name: n, Type: TypeData, Native: true}}, nil
		}
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileSDKFont(rel, n, assetDir, data, chars, licenses, densities)
		if err != nil {
			return nil, err
		}
		a.Native = IsNative(n)
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".ttf"):
		n := name(".ttf")
		at := strings.LastIndexByte(n, '@')
		size, err := strconv.Atoi(n[at+1:])
		if at < 0 || err != nil || size <= 0 {
			return nil, &Error{rel, 0, "write the font size in the file name, e.g. NAME@16.ttf (pixels per em at density 1)"}
		}
		n = n[:at]
		if IsNative(n) && tier != Modern { /* 原生模式的：经典档放空的占位（同 .sdkfont） */
			return []Asset{{Name: n, Type: TypeData, Native: true}}, nil
		}
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileTTF(rel, n, assetDir, data, chars, size, densities)
		if err != nil {
			return nil, err
		}
		a.Native = IsNative(n)
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".bdf"):
		n := name(".bdf")
		chars, _ := os.ReadFile(filepath.Join(assetDir, filepath.FromSlash(n+".chars")))
		a, err := compileBDF(rel, n, assetDir, data, chars)
		if err != nil {
			return nil, err
		}
		return []Asset{a}, nil
	case strings.HasSuffix(base, ".wav"):
		s, err := parseWAV(rel, data)
		if err != nil {
			return nil, err
		}
		kind, n := uint16(SoundSFX), name(".wav")
		if strings.HasSuffix(n, ".music") {
			kind, n = SoundMusic, strings.TrimSuffix(n, ".music")
		}
		return []Asset{{Name: n, Type: TypeSound, Data: EncodeSound(s, kind)}}, nil
	default:
		return []Asset{{Name: rel, Type: TypeData, Data: data}}, nil
	}
}
