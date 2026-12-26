package main

import (
	"encoding/json"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"sort"
	"strconv"
	"strings"

	"github.com/abxys-games/abxys-sdk"
	"github.com/abxys-games/abxys-sdk/internal/toolchain"
	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// deviceTarget 是一个架构档案的交叉编译方法（见 docs/sdk-and-abi.md）。
type deviceTarget struct {
	name    string // 架构档案的名字，也是 build/ 下的目录名
	profile uint32 // 游戏包里的 GW_PROFILE_*
	triple  string // 工具链的目标名
	cflags  []string
	ld      string   // sdk/src/game/arm/ 下的链接脚本
	ldflags []string // 链接 C 库的选项
}

var commonCFlags = []string{"-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-fno-common", "-funsigned-char",
	"-ffp-contract=off", "-fno-math-errno", "-ffunction-sections", "-fdata-sections"}

var deviceTargets = map[string]*deviceTarget{
	"armv7em-dp": {name: "armv7em-dp", profile: packager.ProfileARMv7EMDP, triple: "arm-none-eabi",
		cflags: []string{"-mcpu=cortex-m7", "-mthumb", "-mfloat-abi=hard", "-mfpu=fpv5-d16", "-mword-relocations"},
		ld:     "game.ld", ldflags: []string{"--specs=nano.specs"}},
	// 代码用 ADRP 按页寻址（默认的 small 代码模型），不生成 GOT；这套工具链没有 newlib-nano，用完整的 newlib。
	"aarch64": {name: "aarch64", profile: packager.ProfileAArch64, triple: "aarch64-none-elf",
		cflags: []string{"-mcpu=cortex-a53", "-mcmodel=small", "-fno-pic", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables"},
		ld:     "game-aarch64.ld"},
}

// platform 是 platforms/<id>/profile.json。
type platform struct {
	ID      string   `json:"id"`
	Name    string   `json:"name"`
	Profile string   `json:"profile"`
	Screen  []int    `json:"screen"`
	Buttons []string `json:"buttons"`
	Audio   struct {
		Rate     int `json:"rate"`
		Channels int `json:"channels"`
	} `json:"audio"`
	Effects    int    `json:"effects"`     // 效果等级（GW_INFO_EFFECTS），不写就是 1
	DrawBudget uint32 `json:"draw_budget"` // 60 帧每秒时每帧的绘制预算，不写就是 gnw-zelda 的值
	DrawCosts  string `json:"draw_costs"`  // 记绘制量的权重（"std"、"gnw"，见 sdk/src/core/gw_render.h），不写是 "std"
	GameRAM    uint32 `json:"game_ram"`
	MaxStack   uint32 `json:"max_stack"`
	// 有震动马达（gw_rumble）：Host Runtime 的设置里因此有 Vibration，和设备上一样。
	Rumble bool `json:"rumble"`
	// 能接电视（HDMI）：Host Runtime 的设置里因此有 TV output，和设备上一样。
	TVOutput bool `json:"tv_output"`
	// 同一台机器上还有原厂系统（G&W 双系统）：Host Runtime 的设置里因此有 Original system，和设备上一样。
	StockSystem bool `json:"stock_system"`
	// 平台要的可选功能模块（knownFeatures 里的名字），见 docs/architecture.md 的“按平台构建和可选功能”。
	Features []string `json:"features"`
	// 能运行哪些档位（"classic"、"modern"），见 docs/sdk-and-abi.md 的“档位”。
	Tiers []string `json:"tiers"`
	// 现代档的画面宽度：按屏幕的宽高比从 240 到 427 里取（loadPlatform 算好），0 表示不能运行现代档。
	// gw run、gw test 可以用 --width 改成别的宽度，看游戏在其他比例的屏幕上的样子。
	ModernWidth int `json:"-"`
	// 这次运行的画面模式（"pixel"、"hd"、"native"）：空的时候取游戏做了的、设备支持的最高一层（screenMode）。
	ScreenMode string `json:"-"`
	// 系统的语言（GW_LANG_*，languageCodes 的下标），游戏用 gw_language() 读到；gw run 的 --language。
	Language int `json:"-"`
}

// languageCodes 是系统语言的 BCP 47 短码，下标是 GW_LANG_*（docs/sdk-and-abi.md 的“设备差异”）。
var languageCodes = []string{"en", "zh-Hans"}

// screenModes 是画面模式的名字，下标是 GW_SCREEN_*。
var screenModes = []string{"pixel", "hd", "native"}

// density 是高清模式的倍数：现代档的画面整数放大的倍数，不能高清时是 1（和 firmware/services/screen.c 一样算）。
func (p *platform) density() int {
	n, d := p.hdScale()
	return (n + d - 1) / d
}

// hdScale 是高清模式的倍数 n / d，和 firmware/services/screen.c 的算法相同：屏幕高 ÷ 240 和屏幕宽 ÷ 画面宽里小的那个，
// 约成最简分数，可以是小数（1920×1080 是 9/2）；放不下（一行超过 2048 个物理像素、整屏超过 1920×1200）或不大于 1 时是 1/1。
func (p *platform) hdScale() (int, int) {
	if p.ModernWidth == 0 {
		return 1, 1
	}
	n, d, ok := p.fit(p.ModernWidth, 240)
	if !ok || n == d {
		return 1, 1
	}
	return n, d
}

// fit 是把 cw × ch 的画面等比放进屏幕的倍数 n / d（屏幕宽 ÷ cw 和屏幕高 ÷ ch 里小的那个），约成最简分数；
// 和 firmware/services/screen.c 的 fit 相同：小于 1、大于 6 或者放大后放不下时 ok 为 false。
func (p *platform) fit(cw, ch int) (n, d int, ok bool) {
	n, d = p.Screen[1], ch
	if p.Screen[1]*cw > p.Screen[0]*ch {
		n, d = p.Screen[0], cw
	}
	g := n
	for b := d; b != 0; {
		g, b = b, g%b
	}
	n, d = n/g, d/g
	pw, ph := (cw*n*2+d)/(2*d), (ch*n*2+d)/(2*d)
	return n, d, n >= d && n <= 6*d && pw <= 2048 && pw <= p.Screen[0] && ph <= p.Screen[1] && pw*ph <= 1920*1200
}

// ratioByName 是名字（"4:3"、"3:2"、"16:9"）对应的原生档，不认识时是 nil。
func ratioByName(name string) *packager.Ratio {
	for i := range packager.Ratios {
		if packager.Ratios[i].Name == name {
			return &packager.Ratios[i]
		}
	}
	return nil
}

// useRatio 把屏幕换成原生的一档画布那么大、用原生模式运行（gw run --ratio、测试脚本的 screen native 4:3）：
// 看游戏在那一档比例的屏上的排版。
func (p *platform) useRatio(m *manifest, name string) *problem {
	r := ratioByName(name)
	if r == nil {
		return &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown screen ratio %q", name), Fix: "use 4:3, 3:2 or 16:9"}
	}
	if _, ratios := m.screenLayers(); ratios&r.Flag == 0 {
		return &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("the game has no native %s version", name),
			Fix: fmt.Sprintf("add %q to \"screens\" in game.json and lay out the %d×480 canvas", name, r.Width)}
	}
	p.Screen = []int{r.Width, packager.NativeHeight}
	p.ModernWidth = modernWidth(r.Width, packager.NativeHeight)
	p.ScreenMode = "native"
	return nil
}

// nativeRatio 是游戏做了的原生档（packager.Screens4x3 等的位）里这台屏用哪一档和放大的倍数，和 screen.c 的选法相同：
// 放大后占屏幕最多的一档，画布放不进屏幕的不用；一档都用不了时 ok 为 false。
func (p *platform) nativeRatio(ratios uint32) (r packager.Ratio, n, d int, ok bool) {
	if p.ModernWidth == 0 {
		return r, 1, 1, false
	}
	best := 0
	for _, c := range packager.Ratios {
		if ratios&c.Flag == 0 {
			continue
		}
		cn, cd, fits := p.fit(c.Width, packager.NativeHeight)
		if area := ((c.Width*cn*2 + cd) / (2 * cd)) * ((packager.NativeHeight*cn*2 + cd) / (2 * cd)); fits && area > best {
			best, r, n, d, ok = area, c, cn, cd, true
		}
	}
	return r, n, d, ok
}

// deviceID 是设备的 id：ID 的第一个词（gw test 在别的宽度、模式下再跑一遍时，ID 后面加了说明）。
func (p *platform) deviceID() string {
	id, _, _ := strings.Cut(p.ID, " ")
	return id
}

// supportedModes 是游戏 m 在这台设备上能用的几层（GW_SCREEN_*，从低到高），规则见 gw_api.h 的“画面模式”。
func (p *platform) supportedModes(m *manifest) []int {
	modes := []int{0}
	if p.runTier(m) != "modern" {
		return modes
	}
	hd, ratios := m.screenLayers()
	if hd && p.density() > 1 {
		modes = append(modes, 1)
	}
	if _, _, _, ok := p.nativeRatio(ratios); ok {
		modes = append(modes, 2)
	}
	return modes
}

// screenMode 是这次运行的画面模式（GW_SCREEN_*）：ScreenMode 指定了就用它（游戏要做了这一层、设备也要支持），
// 否则取能用的最高一层。
func (p *platform) screenMode(m *manifest) (int, *problem) {
	modes := p.supportedModes(m)
	if p.ScreenMode == "" {
		return modes[len(modes)-1], nil
	}
	want := slices.Index(screenModes, p.ScreenMode)
	if want < 0 {
		return 0, &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown screen mode %q", p.ScreenMode),
			Fix: "use pixel, hd or native"}
	}
	if !slices.Contains(modes, want) {
		return 0, &problem{Code: "usage.bad_arguments",
			Message: fmt.Sprintf("the game cannot use the %s screen on %s", p.ScreenMode, p.deviceID()),
			Fix:     "list \"hd\" (or the ratios of the native versions) in \"screens\" in game.json, and use a device that supports it"}
	}
	return want, nil
}

// gameArgs 是运行游戏 m 时交给 Host Runtime 的设备参数：hostArgs 加上画面模式和语言。
func (p *platform) gameArgs(m *manifest) ([]string, *problem) {
	mode, prob := p.screenMode(m)
	if prob != nil {
		return nil, prob
	}
	args := append(p.hostArgs(), "--screen-mode", strconv.Itoa(mode))
	// 原生的档由 Host Runtime 和设备上一样自己选；指定用高清时不给，高于像素的一层就是高清。
	if _, ratios := m.screenLayers(); ratios != 0 && mode != 1 {
		args = append(args, "--ratios", strconv.Itoa(int(ratios)))
	}
	if p.Language != 0 {
		args = append(args, "--language", languageCodes[p.Language])
	}
	return args, nil
}

// checkTier 检查这台设备能运行这个游戏；width 不为 0 时把现代档的画面宽度改成它。
func (p *platform) checkTier(m *manifest, width int) *problem {
	if !p.runs(m) {
		return &problem{Code: "usage.bad_platform", Message: fmt.Sprintf("%s cannot run modern-tier games", p.ID),
			Fix: "use --platform rg34xx (or another device whose profile.json lists \"modern\" in tiers), " +
				"or make the game G&W compatible: add \"armv7em-dp\" to targets in game.json"}
	}
	if width != 0 {
		if p.runTier(m) != "modern" || width < 240 || width > 427 {
			return &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("--width %d: only modern-tier games take a width, 240 to 427", width)}
		}
		p.ModernWidth = width
	}
	return nil
}

// runs 是这台设备能不能运行这个游戏：经典档的哪里都能；现代档的要设备有现代档，或者游戏兼容 G&W。
func (p *platform) runs(m *manifest) bool {
	return m.Tier == "classic" || p.ModernWidth != 0 || m.gnwCompatible()
}

// runTier 是游戏在这台设备上按哪个档位运行：兼容 G&W 的现代档游戏在没有现代档的设备上按经典档，其余按游戏自己的。
func (p *platform) runTier(m *manifest) string {
	if m.Tier == "modern" && p.ModernWidth == 0 {
		return "classic"
	}
	return m.Tier
}

// modernWidth 是现代档在 w×h 的屏幕上的画面宽度：高 240 时按宽高比取整，限制在 240 到 427 之间。
func modernWidth(w, h int) int {
	return min(427, max(240, 240*w/h)) // 向下取整：高清按屏幕高 ÷ 240 放大时宽度放得下（1920×1080 是 426）
}

// platformIDs 列出嵌在 gw 里的平台，按名字排序。
func platformIDs() []string {
	entries, _ := gwgo.Platforms.ReadDir("platforms")
	var ids []string
	for _, e := range entries {
		if e.IsDir() {
			ids = append(ids, e.Name())
		}
	}
	sort.Strings(ids)
	return ids
}

// defaultPlatform 是没有指定设备时用的设备描述：经典档的游戏在 G&W 上运行，现代档的在 RG34XX 上。
const defaultPlatform = "gnw-zelda"

// knownFeatures 是设备描述的 features 能写的可选功能模块；实现它们的源码只在 gwgo 仓库里（launcher_host.go 的 featureModules）。
var knownFeatures = []string{"store"}

// platformFor 是游戏默认的设备：id 为空时按档位挑。
func platformFor(m *manifest, id string) string {
	if id != "" {
		return id
	}
	if m.Tier == "modern" {
		return "rg34xx"
	}
	return defaultPlatform
}

// loadPlatform 读设备描述文件：id 是嵌在 gw 里的平台名，或者一个 .json 文件的路径。
func loadPlatform(id string) (*platform, error) {
	var data []byte
	var err error
	if strings.HasSuffix(id, ".json") {
		data, err = os.ReadFile(id)
	} else {
		data, err = gwgo.Platforms.ReadFile("platforms/" + id + "/profile.json")
	}
	if err != nil {
		return nil, err
	}
	var p platform
	if err := json.Unmarshal(data, &p); err != nil {
		return nil, err
	}
	if len(p.Screen) != 2 || p.Screen[0] < 320 || p.Screen[1] < 240 {
		return nil, fmt.Errorf("device description %s: screen must be [width, height], at least 320x240", id)
	}
	for _, b := range p.Buttons {
		if _, ok := buttonBits[b]; !ok {
			return nil, fmt.Errorf("device description %s: unknown button %q", id, b)
		}
	}
	if p.Effects == 0 {
		p.Effects = 1
	}
	if p.Effects < 1 || p.Effects > 255 {
		return nil, fmt.Errorf("device description %s: effects must be 1..255", id)
	}
	if p.DrawBudget == 0 {
		p.DrawBudget = 1300000
		if p.DrawCosts == "" {
			p.DrawCosts = "gnw"
		}
	}
	if p.DrawCosts == "" {
		p.DrawCosts = "std"
	}
	if p.DrawCosts != "std" && p.DrawCosts != "gnw" {
		return nil, fmt.Errorf("device description %s: draw_costs must be \"std\" or \"gnw\"", id)
	}
	for _, t := range p.Tiers {
		if t != "classic" && t != "modern" {
			return nil, fmt.Errorf("device description %s: unknown tier %q", id, t)
		}
		if t == "modern" {
			p.ModernWidth = modernWidth(p.Screen[0], p.Screen[1])
		}
	}
	for _, f := range p.Features {
		if !slices.Contains(knownFeatures, f) {
			return nil, fmt.Errorf("device description %s: unknown feature %q", id, f)
		}
	}
	return &p, nil
}

// buttonMask 是这台设备有的逻辑按键（按位，按键名和位的对应在 testscript.go）。
func (p *platform) buttonMask() uint32 {
	var mask uint32
	for _, b := range p.Buttons {
		mask |= buttonBits[b]
	}
	return mask
}

// hostArgs 把设备参数交给 Host Runtime（simulator/port.c 的 port_option）。
func (p *platform) hostArgs() []string {
	device := p.deviceID()
	args := []string{"--screen", fmt.Sprintf("%dx%d", p.Screen[0], p.Screen[1]), "--buttons", fmt.Sprintf("%x", p.buttonMask()),
		"--game-ram", strconv.FormatUint(uint64(p.GameRAM), 10), "--effects", strconv.Itoa(p.Effects),
		"--draw-budget", strconv.FormatUint(uint64(p.DrawBudget), 10), "--draw-costs", p.DrawCosts, "--device", device}
	if p.ModernWidth != 0 {
		args = append(args, "--width", strconv.Itoa(p.ModernWidth))
	}
	if p.Rumble {
		args = append(args, "--rumble", "on")
	}
	if p.TVOutput {
		args = append(args, "--tv-output", "on")
	}
	if p.StockSystem {
		args = append(args, "--stock-system", "on")
	}
	return args
}

// platformProblem 把读设备描述文件的错误转成给用户看的问题。
func platformProblem(id string, err error) problem {
	return problem{Code: "usage.bad_platform", Message: "cannot read the device description " + id + ": " + err.Error(),
		Fix: "use a platform name (" + defaultPlatform + ") or the path of a profile.json"}
}

type buildResult struct {
	Project     string `json:"project"`
	Profile     string `json:"profile"`
	ELF         string `json:"elf"`
	Map         string `json:"map"`
	CodeSize    uint32 `json:"code_size"`
	BSSSize     uint32 `json:"bss_size"`
	Relocations int    `json:"relocations"`
}

// buildArm 交叉编译游戏的 armv7em-dp 版本，返回 ELF 的路径和转换结果。
func buildArm(dir string) (string, *packager.Code, *problem) {
	return buildDevice(dir, deviceTargets["armv7em-dp"])
}

// buildDevice 按架构档案交叉编译游戏，返回 ELF 的路径和转换结果。armv7em-dp 的输出目录是 build/arm，其余是 build/<档案名>。
func buildDevice(dir string, t *deviceTarget) (string, *packager.Code, *problem) {
	gcc := t.triple + "-gcc"
	bin := toolchain.GnuBin(t.triple)
	if bin == "" {
		return "", nil, &problem{Code: "build.no_toolchain", Message: gcc + " not found", Fix: "run 'gw setup'"}
	}
	sdk, err := sdkRoot()
	if err != nil {
		return "", nil, &problem{Code: "internal.sdk", Message: "cannot unpack SDK: " + err.Error()}
	}
	srcs, err := gameSources(dir)
	if err != nil {
		return "", nil, &problem{Code: "build.no_sources", Message: err.Error(), Fix: "put the game's C files under src/"}
	}
	sdkSrcs, _ := filepath.Glob(filepath.Join(sdk, "sdk", "src", "game", "*.c"))
	srcs = append(srcs, sdkSrcs...)
	srcs = append(srcs, filepath.Join(sdk, "sdk", "src", "game", "arm", "syscalls.c"))
	sub := t.name
	if t.name == "armv7em-dp" {
		sub = "arm"
	}
	outDir := filepath.Join(dir, "build", sub)
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return "", nil, &problem{Code: "internal.io", Message: err.Error()}
	}
	gen, p := prepareAssets(dir, assetScanSources(dir, nil))
	if p != nil {
		return "", nil, p
	}
	elfPath := filepath.Join(outDir, "game.elf")
	args := append([]string{}, commonCFlags...)
	args = append(args, t.cflags...)
	args = append(args, "-I", filepath.Join(sdk, "sdk", "include"), "-I", filepath.Join(dir, "src"), "-I", gen)
	args = append(args, srcs...)
	args = append(args, "-nostartfiles")
	args = append(args, t.ldflags...)
	args = append(args, "-T", filepath.Join(sdk, "sdk", "src", "game", "arm", t.ld),
		"-Wl,--emit-relocs", "-Wl,--gc-sections", "-Wl,-Map,"+filepath.Join(outDir, "game.map"),
		"-lm", "-o", elfPath)
	if msg, err := exec.Command(filepath.Join(bin, gcc), args...).CombinedOutput(); err != nil {
		return "", nil, &problem{Code: "build.compile_failed", Message: "compiling for the device failed:\n" + strings.TrimSpace(string(msg)),
			Fix: "fix the errors above in src/"}
	}
	code, err := packager.Convert(elfPath)
	if err != nil {
		return "", nil, &problem{Code: "build.convert_failed", Message: err.Error()}
	}
	return elfPath, code, nil
}

func cmdBuild(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("build")
	target := fs.String("target", "armv7em-dp", "architecture profile: armv7em-dp or aarch64")
	pos, code, done := parseArgs(fs, "build", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("build")
	res := &buildResult{Project: dir, Profile: *target}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			if res.ELF != "" {
				fmt.Fprintf(w, "built %s: %d bytes of code and data, %d bytes of BSS, %d relocations\n",
					res.ELF, res.CodeSize, res.BSSSize, res.Relocations)
			}
		})
	}
	t := deviceTargets[*target]
	if t == nil {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown target %q", *target),
			Fix: "use --target armv7em-dp or --target aarch64"})
		return finish()
	}
	if _, p := loadManifest(dir); p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	elfPath, c, p := buildDevice(dir, t)
	// armv7em-dp 的重定位由 gw validate 逐条解释；其他档案在这里直接报错。
	if p == nil && t.name != "armv7em-dp" && len(c.BadRelocs) > 0 {
		b := c.BadRelocs[0]
		p = &problem{Code: "build.bad_relocation", Message: fmt.Sprintf("%d relocations cannot be loaded at another address, the first is %s at 0x%x in %s",
			len(c.BadRelocs), b.Type, b.Offset, b.Function), Fix: "gw validate explains the relocation rules"}
	}
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	res.ELF, res.Map = elfPath, strings.TrimSuffix(elfPath, ".elf")+".map"
	res.CodeSize, res.BSSSize, res.Relocations = uint32(len(c.Image)), c.BSS, len(c.Relocs)
	return finish()
}
