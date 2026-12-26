package main

import (
	"fmt"
	"image/png"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"sort"
	"strconv"
	"strings"
	"unicode"
	"unicode/utf8"

	"github.com/abxys-games/abxys-sdk/internal/fb"
	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// 与 sdk/include/gw/gw_common.h 一致（由测试比对）。
const (
	abiMajor = 2
	abiMinor = 16
)

// 系统数学库里结果因实现而异的函数（见 docs/sdk-and-abi.md 的“确定性”）。sqrt、floor、fabs 等
// 结果精确、各平台一致，不在其中。
var nondeterministicMath = func() map[string]bool {
	m := map[string]bool{}
	for _, f := range strings.Fields("sin cos tan asin acos atan atan2 sinh cosh tanh asinh acosh atanh " +
		"exp exp2 expm1 log log2 log10 log1p pow cbrt hypot erf erfc lgamma tgamma sincos") {
		m[f], m[f+"f"], m[f+"l"] = true, true, true
	}
	return m
}()

var buttonMasks = map[string]uint32{"dpad": 0x0F, "up": 1, "down": 2, "left": 4, "right": 8,
	"a": 16, "b": 32, "start": 64, "select": 128, "x": 1 << 8, "y": 1 << 9, "l1": 1 << 10, "r1": 1 << 11}

// tierPlatform 是按哪台设备的预算检查这个档位的游戏：经典档按 G&W，现代档按 RG34XX（现代档的预算就是它的，
// 见 docs/sdk-and-abi.md 的“档位”）。
var tierPlatform = map[string]string{"classic": "gnw-zelda", "modern": "rg34xx"}

var semver = regexp.MustCompile(`^(\d+)\.(\d+)\.(\d+)$`)

// memoryReport 是游戏的一份代码（架构档案 Target）在对应的设备上占用的内存。
type memoryReport struct {
	Target      string `json:"target"`
	Platform    string `json:"platform"`
	Relocations int    `json:"relocations"`
	Code        uint32 `json:"code"`  // 代码和已初始化数据
	BSS         uint32 `json:"bss"`   // 清零的数据
	Heap        uint32 `json:"heap"`  // game.json 声明的堆
	Total       uint32 `json:"total"` // 以上三项之和，占用游戏区
	Budget      uint32 `json:"budget"`
	Stack       uint32 `json:"stack"`
	MaxStk      uint32 `json:"max_stack"`
}

type validateResult struct {
	Project string          `json:"project"`
	Memory  []*memoryReport `json:"memory"` // targets 里每个架构档案一项
}

// targetPlatform 是按哪台设备的预算检查一个架构档案的代码：armv7em-dp 是 G&W，aarch64 是 RG34XX。
var targetPlatform = map[string]string{"armv7em-dp": "gnw-zelda", "aarch64": "rg34xx"}

// validated 是校验通过后打包要用的东西。
type validated struct {
	m      *manifest
	code   map[string]*packager.Code // 按架构档案
	header packager.Header
}

// validateProject 编译并检查游戏，把发现的问题记进 out。
func validateProject(dir string, out *output, res *validateResult) *validated {
	m, p := loadManifest(dir)
	if p != nil {
		out.fail(exitFailed, *p)
		return nil
	}
	plat, err := loadPlatform(tierPlatform[m.Tier])
	if err != nil {
		out.fail(exitInternal, problem{Code: "internal.platform", Message: err.Error()})
		return nil
	}
	v := &validated{m: m, code: map[string]*packager.Code{}}
	bad := func(code, msg, fix string) { out.fail(exitFailed, problem{Code: code, Message: msg, Fix: fix}) }

	// 清单
	if m.Format != 1 {
		bad("validate.manifest", fmt.Sprintf("format is %d, must be 1", m.Format), "set \"format\": 1")
	}
	if !gameID.MatchString(m.ID) || len(m.ID) >= 64 {
		bad("validate.manifest", fmt.Sprintf("id %q must be reverse-domain like org.example.snake (lowercase, under 64 bytes)", m.ID), "fix \"id\" in game.json")
	}
	if m.Name == "" || len(m.Name) >= 32 {
		bad("validate.manifest", "name must be 1..31 bytes", "fix \"name\" in game.json")
	}
	if len(m.NameZh) >= packager.NameZhLen || strings.TrimSpace(m.NameZh) != m.NameZh || strings.ContainsFunc(m.NameZh, func(r rune) bool { return !unicode.IsPrint(r) }) {
		bad("validate.manifest", "name_zh is the game's Chinese name: at most 15 Chinese characters, one line, no spaces around it", "fix \"name_zh\" in game.json")
	}
	sv := semver.FindStringSubmatch(m.Version)
	var ver [3]uint16
	for i := 1; sv != nil && i <= 3; i++ {
		n, err := strconv.ParseUint(sv[i], 10, 16)
		if err != nil {
			sv = nil
			break
		}
		ver[i-1] = uint16(n)
	}
	if sv == nil {
		bad("validate.manifest", fmt.Sprintf("version %q must be MAJOR.MINOR.PATCH, each 0..65535", m.Version), "use a version like 1.0.0")
	}
	if m.ABI != abiMajor {
		bad("validate.manifest", fmt.Sprintf("abi is %d, this SDK is ABI %d", m.ABI, abiMajor), fmt.Sprintf("set \"abi\": %d", abiMajor))
	}
	hasTarget := false
	for _, t := range m.Targets {
		hasTarget = hasTarget || t == plat.Profile
		if deviceTargets[t] == nil {
			bad("validate.manifest", fmt.Sprintf("unknown target %q", t), "targets can list armv7em-dp and aarch64")
		}
	}
	if !hasTarget {
		bad("validate.manifest", fmt.Sprintf("targets must include %q", plat.Profile), fmt.Sprintf("set \"targets\": [\"%s\"]", plat.Profile))
	}
	var buttons uint32
	for _, b := range m.Buttons {
		mask, ok := buttonMasks[b]
		if !ok {
			bad("validate.manifest", fmt.Sprintf("unknown button %q", b), "use dpad, up, down, left, right, a, b, start, select; modern-tier games also x, y, l1, r1")
		}
		if mask > 0xFF && m.Tier != "modern" {
			bad("validate.manifest", fmt.Sprintf("button %q exists only on modern handhelds", b), "set \"tier\": \"modern\" or drop the button")
		} else if mask > 0xFF && m.gnwCompatible() {
			bad("validate.manifest", fmt.Sprintf("button %q is not on the G&W, and the game is G&W compatible (armv7em-dp in targets)", b),
				"drop it from buttons and use it only as an extra: check gw->sys->buttons_available() and keep the game playable without it")
		}
		buttons |= mask
	}
	// assets/ 下的图片都会作为素材打进包里，封面放在那里就多一份，用 gw_preload_all 的游戏还会把它载入堆。
	if rel := filepath.ToSlash(filepath.Clean(m.Cover)); m.Cover != "" && strings.HasPrefix(rel, "assets/") {
		bad("validate.cover", fmt.Sprintf("cover %s is inside assets/, so it would also be packed as an asset", m.Cover),
			fmt.Sprintf("move it out of assets/ (for example to cover.png in the project directory) and set \"cover\": %q", filepath.ToSlash(filepath.Base(m.Cover))))
	} else if m.Cover != "" {
		if err := checkCover(filepath.Join(dir, m.Cover)); err != nil {
			bad("validate.cover", err.Error(), fmt.Sprintf("make %s a %dx%d PNG, or remove \"cover\" to get a plain one", m.Cover, packager.CoverWidth, packager.CoverHeight))
		}
	}
	for _, msg := range checkScreenshots(dir, m.Screenshots) {
		bad("validate.screenshots", msg, fmt.Sprintf("list 1 to %d snapshots from tests/golden/ that each show a different feature, "+
			"each with a short caption in zh and en (see guide/publish.md in the project)", maxScreenshots))
	}
	if msg := checkArt(dir, m.Art); msg != "" {
		bad("validate.art", msg, fmt.Sprintf("set \"art\" to a snapshot taken on a 3:2 screen at least %d pixels wide (for example 'platform rg34xx' "+
			"at the start of the title screen), showing the game's scene and title without menus, scores or button prompts (see guide/publish.md in the project)", minArtWidth))
	}

	// 编译 targets 里的每个架构档案，检查重定位、系统数学库，按档案对应的设备检查内存。
	// 兼容 G&W 的现代档游戏就这样同时守 RG34XX 和 G&W 两份预算。
	for _, name := range m.Targets {
		t := deviceTargets[name]
		if t == nil {
			continue
		}
		_, code, p := buildDevice(dir, t)
		if p != nil {
			out.fail(exitFailed, *p)
			return nil
		}
		v.code[name] = code
		for _, r := range code.BadRelocs {
			where := ""
			if r.Function != "" {
				where = " in " + r.Function
			}
			fix := "do not use inline assembly or compiler flags that load addresses with MOVW/MOVT; gw build already passes -mword-relocations"
			if name != "armv7em-dp" {
				fix = "take addresses only in ways the compiler turns into absolute words or PC-relative code (no inline assembly)"
			}
			bad("validate.relocation", fmt.Sprintf("%s: unsupported relocation %s at offset 0x%x%s: the loader only patches absolute address words",
				name, r.Type, r.Offset, where), fix)
		}
		var math []string
		for _, sym := range code.Symbols {
			if nondeterministicMath[sym] && !slices.Contains(math, sym) {
				math = append(math, sym)
			}
		}
		sort.Strings(math)
		if len(math) > 0 {
			bad("validate.math_lib", "uses the system math library: "+strings.Join(math, ", ")+"; its results differ between the desktop and the device",
				"use the SDK versions from <gw/gw_math.h>: gw_sinf, gw_cosf, gw_atan2f, gw_sqrtf, or the fixed-point gw_sin / gw_cos / gw_atan2")
		}
		dev, err := loadPlatform(targetPlatform[name])
		if err != nil {
			out.fail(exitInternal, problem{Code: "internal.platform", Message: err.Error()})
			return nil
		}
		heap := m.heap
		if name == "armv7em-dp" {
			heap = m.heapFor("classic") // 兼容 G&W 的现代档游戏：G&W 版的堆
		}
		mem := &memoryReport{Target: name, Platform: dev.ID, Relocations: len(code.Relocs), Code: uint32(len(code.Image)), BSS: code.BSS,
			Heap: heap, Budget: dev.GameRAM, Stack: m.stack, MaxStk: dev.MaxStack}
		mem.Total = mem.Code + mem.BSS + mem.Heap
		res.Memory = append(res.Memory, mem)
		if uint64(mem.Code)+uint64(mem.BSS)+uint64(mem.Heap) > uint64(dev.GameRAM) {
			bad("validate.memory", fmt.Sprintf("needs %d bytes (code %d + bss %d + heap %d), the game area of %s has %d",
				uint64(mem.Code)+uint64(mem.BSS)+uint64(mem.Heap), mem.Code, mem.BSS, mem.Heap, dev.ID, dev.GameRAM),
				"lower memory.heap in game.json (a G&W-compatible game can give its G&W version a smaller memory.gnw_heap) or shrink large static arrays")
		}
		if m.stack > dev.MaxStack {
			bad("validate.stack", fmt.Sprintf("memory.stack is %d bytes, at most %d on %s", m.stack, dev.MaxStack, dev.ID), "lower memory.stack in game.json")
		}
	}
	w, h := m.screen()
	v.header = packager.Header{ABIMajor: abiMajor, ABIMinor: abiMinor, ID: m.ID, Name: m.Name, Version: ver,
		FPS: uint8(m.FPS), Tier: uint8(m.tier()), Width: w, Height: h, Buttons: buttons,
		HeapSize: m.heap, StackSize: m.stack}
	return v
}

func checkCover(path string) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	cfg, err := png.DecodeConfig(f)
	if err != nil {
		return fmt.Errorf("%s: %v", path, err)
	}
	small := cfg.Width == packager.CoverWidth && cfg.Height == packager.CoverHeight
	large := cfg.Width == packager.Cover2xWidth && cfg.Height == packager.Cover2xHeight
	if !small && !large {
		return fmt.Errorf("%s is %dx%d, the cover must be %dx%d or %dx%d", path, cfg.Width, cfg.Height,
			packager.Cover2xWidth, packager.Cover2xHeight, packager.CoverWidth, packager.CoverHeight)
	}
	return nil
}

func cmdValidate(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("validate")
	pos, code, done := parseArgs(fs, "validate", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("validate")
	res := &validateResult{Project: dir}
	out.Result = res
	validateProject(dir, out, res)
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printValidate(w, out, res) })
}

func printValidate(w io.Writer, out *output, res *validateResult) {
	for _, m := range res.Memory {
		fmt.Fprintf(w, "%s on %s: memory %d of %d bytes (code %d, bss %d, heap %d), stack %d of %d, %d relocations\n",
			m.Target, m.Platform, m.Total, m.Budget, m.Code, m.BSS, m.Heap, m.Stack, m.MaxStk, m.Relocations)
	}
	if out.OK {
		fmt.Fprintln(w, "valid")
	}
}

// 宣传截图（game.json 的 screenshots）：取自测试的基准图，最多 8 张，每张配一句中英文说明。
// 原因：截图要展示游戏不同的核心特色；取自基准图，画面就是游戏真实的样子，游戏改了 gw test 会提醒更新。
// 这里只拦得住几乎一模一样的图和重复的说明：像素画背景大块相同，不同的界面也可能只差 1% 的像素，
// “每张展示一个不同的特色”靠 AGENTS.md 里的规则和发布前看图。
const (
	maxScreenshots   = 8
	maxCaptionRunes  = 50
	minShotDifferent = 0.005 // 两张截图至少有 0.5% 的像素不同
)

func checkScreenshots(dir string, shots []screenshot) []string {
	var errs []string
	if len(shots) > maxScreenshots {
		errs = append(errs, fmt.Sprintf("%d screenshots, at most %d", len(shots), maxScreenshots))
	}
	frames := make([]*fb.Frame, len(shots))
	seen := map[string]bool{}
	captions := map[string]string{} // 说明 → 截图
	for _, s := range shots {
		for _, lang := range []string{"zh", "en"} {
			c := strings.ToLower(strings.TrimSpace(s.Caption[lang]))
			if c == "" {
				continue
			}
			if other, ok := captions[lang+":"+c]; ok && other != s.Snapshot {
				errs = append(errs, fmt.Sprintf("screenshots %q and %q have the same %s caption; each should show a different feature", other, s.Snapshot, lang))
			}
			captions[lang+":"+c] = s.Snapshot
		}
	}
	for i, s := range shots {
		if s.Snapshot == "" || strings.ContainsAny(s.Snapshot, "/\\.") {
			errs = append(errs, fmt.Sprintf("screenshot %d: \"snapshot\" must be a snapshot name like \"title\"", i+1))
			continue
		}
		if seen[s.Snapshot] {
			errs = append(errs, fmt.Sprintf("screenshot %q is listed twice", s.Snapshot))
			continue
		}
		seen[s.Snapshot] = true
		for _, lang := range []string{"zh", "en"} {
			c := strings.TrimSpace(s.Caption[lang])
			if c == "" {
				errs = append(errs, fmt.Sprintf("screenshot %q has no %s caption", s.Snapshot, lang))
			} else if utf8.RuneCountInString(c) > maxCaptionRunes {
				errs = append(errs, fmt.Sprintf("the %s caption of screenshot %q is longer than %d characters", lang, s.Snapshot, maxCaptionRunes))
			}
		}
		for lang := range s.Caption {
			if lang != "zh" && lang != "en" {
				errs = append(errs, fmt.Sprintf("screenshot %q: caption language %q, use zh and en", s.Snapshot, lang))
			}
		}
		f, err := fb.ReadPNG(filepath.Join(dir, "tests", "golden", s.Snapshot+".png"))
		if err != nil {
			errs = append(errs, fmt.Sprintf("screenshot %q: %v (add 'snapshot %s' to a test script and run gw test --update)", s.Snapshot, err, s.Snapshot))
			continue
		}
		frames[i] = f
	}
	for i := range frames {
		for j := i + 1; j < len(frames); j++ {
			if frames[i] == nil || frames[j] == nil {
				continue
			}
			if d := differentPixels(frames[i], frames[j]); d < minShotDifferent {
				errs = append(errs, fmt.Sprintf("screenshots %q and %q are nearly the same (%.1f%% of the pixels differ); each should show a different feature",
					shots[i].Snapshot, shots[j].Snapshot, d*100))
			}
		}
	}
	return errs
}

// 主视觉（game.json 的 art）：一张 3:2 的基准图，宽至少 720。原因：网站的游戏卡片和分享卡片是 3:2 的大图，
// 小于 720 宽的放大后发糊；比例不对就要裁掉画面。画面里不放菜单和分数靠 AGENTS.md 里的规则和发布前看图。
const minArtWidth = 720

func checkArt(dir, art string) string {
	if art == "" {
		return ""
	}
	if strings.ContainsAny(art, "/\\.") {
		return fmt.Sprintf("art %q: must be a snapshot name like \"art\"", art)
	}
	f, err := fb.ReadPNG(filepath.Join(dir, "tests", "golden", art+".png"))
	if err != nil {
		return fmt.Sprintf("art %q: %v (add 'snapshot %s' to a test script and run gw test --update)", art, err, art)
	}
	if f.W*2 != f.H*3 {
		return fmt.Sprintf("art %q is %dx%d, not 3:2", art, f.W, f.H)
	}
	if f.W < minArtWidth {
		return fmt.Sprintf("art %q is %d pixels wide, at least %d", art, f.W, minArtWidth)
	}
	return ""
}

// differentPixels 是两张图不同的像素所占的比例；大小不同算全部不同。
func differentPixels(a, b *fb.Frame) float64 {
	if a.W != b.W || a.H != b.H || len(a.Pix) == 0 {
		return 1
	}
	n := 0
	for k := range a.Pix {
		if a.Pix[k] != b.Pix[k] {
			n++
		}
	}
	return float64(n) / float64(len(a.Pix))
}
