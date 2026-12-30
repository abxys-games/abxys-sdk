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

// deviceTarget describes how to cross-compile for one architecture profile (see docs/sdk-and-abi.md).
type deviceTarget struct {
	name    string // name of the architecture profile, also the directory name under build/
	profile uint32 // GW_PROFILE_* in the game package
	triple  string // target name of the toolchain
	cflags  []string
	ld      string   // linker script under sdk/src/game/arm/
	ldflags []string // options for linking the C library
}

var commonCFlags = []string{"-std=c11", "-O2", "-g", "-Wall", "-Wextra", "-fno-common", "-funsigned-char",
	"-ffp-contract=off", "-fno-math-errno", "-ffunction-sections", "-fdata-sections"}

var deviceTargets = map[string]*deviceTarget{
	"armv7em-dp": {name: "armv7em-dp", profile: packager.ProfileARMv7EMDP, triple: "arm-none-eabi",
		cflags: []string{"-mcpu=cortex-m7", "-mthumb", "-mfloat-abi=hard", "-mfpu=fpv5-d16", "-mword-relocations"},
		ld:     "game.ld", ldflags: []string{"--specs=nano.specs"}},
	// The code addresses pages with ADRP (the default small code model) and has no GOT. This toolchain has no
	// newlib-nano, so the full newlib is used.
	"aarch64": {name: "aarch64", profile: packager.ProfileAArch64, triple: "aarch64-none-elf",
		cflags: []string{"-mcpu=cortex-a53", "-mcmodel=small", "-fno-pic", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables"},
		ld:     "game-aarch64.ld"},
}

// platform is platforms/<id>/profile.json.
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
	Effects    int    `json:"effects"`     // effect level (GW_INFO_EFFECTS), 1 if omitted
	DrawBudget uint32 `json:"draw_budget"` // draw budget per frame at 60 frames per second; the value of gnw-zelda if omitted
	DrawCosts  string `json:"draw_costs"`  // weights for counting draw work ("std" or "gnw", see sdk/src/core/gw_render.h); "std" if omitted
	GameRAM    uint32 `json:"game_ram"`
	HDMemory   int    `json:"hd_memory"` // HD memory in MB that a game may fill on this device (GW_INFO_HD_MEMORY); if omitted, what every device with this screen has
	MaxStack   uint32 `json:"max_stack"`
	// Has a rumble motor (gw_rumble): the settings of the Host Runtime then have Vibration, as on the device.
	Rumble bool `json:"rumble"`
	// Can connect to a TV (HDMI): the settings of the Host Runtime then have TV output, as on the device.
	TVOutput bool `json:"tv_output"`
	// The original system is still on the same machine (G&W dual boot): the settings of the Host Runtime then
	// have Original system, as on the device.
	StockSystem bool `json:"stock_system"`
	// Optional feature modules that the platform needs (names in knownFeatures), see docs/architecture.md.
	Features []string `json:"features"`
	// The profiles it can run ("classic", "modern"), see docs/sdk-and-abi.md.
	Tiers []string `json:"tiers"`
	// Width of the picture in the modern profile: 240 to 427 according to the aspect ratio of the screen
	// (computed by loadPlatform). 0 means that it cannot run the modern profile. gw run and gw test can set
	// another width with --width, to see the game at the aspect ratio of other screens.
	ModernWidth int `json:"-"`
	// Screen mode of this run ("pixel", "hd" or "native"). If empty, the highest mode that the game has and the
	// device supports (screenMode).
	ScreenMode string `json:"-"`
	// Only in gw test: exactly these effects of the game are on (bits in hexadecimal; empty: the system decides), and the
	// file that gets the draw cost of every frame.
	EffectsOn, DrawLog string `json:"-"`
	// System language (GW_LANG_*, an index into languageCodes), read by the game with gw_language(); --language
	// of gw run.
	Language int `json:"-"`
}

// languageCodes are the BCP 47 codes of the system languages, indexed by GW_LANG_* (docs/sdk-and-abi.md).
var languageCodes = []string{"en", "zh-Hans"}

// screenModes are the names of the screen modes, indexed by GW_SCREEN_*.
var screenModes = []string{"pixel", "hd", "native"}

// density is the scale of hd mode rounded up to a whole number, or 1 if hd is not possible (computed as in
// firmware/services/screen.c).
func (p *platform) density() int {
	n, d := p.hdScale()
	return (n + d - 1) / d
}

// hdScale is the scale n / d of hd mode, computed as in firmware/services/screen.c: the smaller of screen
// height ÷ 240 and screen width ÷ picture width, reduced to lowest terms. It can be fractional (9/2 for
// 1920×1080). It is 1/1 if the result does not fit (more than 2048 physical pixels in a row or more than
// 1920×1200 in total), is above 6 or is not above 1.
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

// fit is the scale n / d that fits a cw × ch picture into the screen with its aspect ratio kept (the smaller of
// screen width ÷ cw and screen height ÷ ch), reduced to lowest terms. It is the same as fit in
// firmware/services/screen.c: ok is false if the scale is below 1 or above 6, or if the scaled picture does not
// fit.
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

// ratioByName returns the native ratio for a name ("4:3", "3:2", "16:9"), or nil if it is unknown.
func ratioByName(name string) *packager.Ratio {
	for i := range packager.Ratios {
		if packager.Ratios[i].Name == name {
			return &packager.Ratios[i]
		}
	}
	return nil
}

// useRatio changes the screen to the size of one native canvas and runs in native mode (gw run --ratio, "screen
// native 4:3" in test scripts), to see the layout of the game on a screen of that ratio.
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

// nativeRatio chooses, among the native ratios that the game has (bits such as packager.Screens4x3), the one
// this screen uses and its scale, by the same rules as screen.c: the one that covers most of the screen after
// scaling, leaving out canvases that do not fit. ok is false if none can be used.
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

// deviceID is the id of the device: the first word of ID (when gw test runs again at another width or in
// another mode, a description is added after it).
func (p *platform) deviceID() string {
	id, _, _ := strings.Cut(p.ID, " ")
	return id
}

// supportedModes returns the modes that game m can use on this device (GW_SCREEN_*, lowest first). See gw_api.h
// for the rules on screen modes.
func (p *platform) supportedModes(m *manifest) []int {
	modes := []int{0}
	if p.runTier(m) != "modern" {
		if m.HDOnly {
			return nil
		}
		return modes
	}
	hd, ratios := m.screenLayers()
	if hd && p.density() > 1 {
		modes = append(modes, 1)
	}
	if _, _, _, ok := p.nativeRatio(ratios); ok {
		modes = append(modes, 2)
	}
	if m.HDOnly {
		return modes[1:] // no pixel layer
	}
	return modes
}

// screenMode is the screen mode of this run (GW_SCREEN_*): ScreenMode if it is set (the game must have that
// mode and the device must support it), otherwise the highest mode available.
func (p *platform) screenMode(m *manifest) (int, *problem) {
	modes := p.supportedModes(m)
	if len(modes) == 0 {
		return 0, &problem{Code: "usage.bad_platform",
			Message: fmt.Sprintf("the screen of %s is too small for this game: game.json says \"hd_only\"", p.ID),
			Fix:     "use a device whose screen is larger, such as --platform rg34xx"}
	}
	if p.ScreenMode == "" {
		return modes[len(modes)-1], nil
	}
	want := slices.Index(screenModes, p.ScreenMode)
	if want < 0 {
		return 0, &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown screen mode %q", p.ScreenMode),
			Fix: "use pixel, hd or native"}
	}
	if m.HDOnly && want == 0 {
		return 0, &problem{Code: "usage.bad_arguments", Message: "the game has no pixel screen: game.json says \"hd_only\"",
			Fix: "use hd or native"}
	}
	if !slices.Contains(modes, want) {
		return 0, &problem{Code: "usage.bad_arguments",
			Message: fmt.Sprintf("the game cannot use the %s screen on %s", p.ScreenMode, p.deviceID()),
			Fix:     "list \"hd\" (or the ratios of the native versions) in \"screens\" in game.json, and use a device that supports it"}
	}
	return want, nil
}

// gameArgs returns the device arguments given to the Host Runtime to run game m: hostArgs plus the screen mode
// and the language.
func (p *platform) gameArgs(m *manifest) ([]string, *problem) {
	mode, prob := p.screenMode(m)
	if prob != nil {
		return nil, prob
	}
	args := append(p.hostArgs(), "--screen-mode", strconv.Itoa(mode))
	// The Host Runtime chooses the native ratio itself, as on the device. When hd is requested the ratios are
	// not passed, so that the mode above pixel is hd.
	if _, ratios := m.screenLayers(); ratios != 0 && mode != 1 {
		args = append(args, "--ratios", strconv.Itoa(int(ratios)))
	}
	if p.Language != 0 {
		args = append(args, "--language", languageCodes[p.Language])
	}
	return args, nil
}

// checkTier checks that this device can run the game. If width is not 0, the picture width of the modern
// profile is changed to it.
func (p *platform) checkTier(m *manifest, width int) *problem {
	if m.HDOnly && !p.runs(m) {
		return &problem{Code: "usage.bad_platform",
			Message: fmt.Sprintf("the screen of %s is too small for this game: game.json says \"hd_only\"", p.ID),
			Fix:     "use a device whose screen is larger than 240 rows, such as --platform rg34xx"}
	}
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

// runs reports whether this device can run the game: classic games run everywhere; modern games need a device
// with the modern profile, or must be compatible with G&W.
func (p *platform) runs(m *manifest) bool {
	if m.HDOnly && len(p.supportedModes(m)) == 0 {
		return false
	}
	return m.Tier == "classic" || p.ModernWidth != 0 || m.gnwCompatible()
}

// runTier is the profile in which the game runs on this device: a modern game compatible with G&W runs in the
// classic profile on a device without the modern one; any other game runs in its own profile.
func (p *platform) runTier(m *manifest) string {
	if m.Tier == "modern" && p.ModernWidth == 0 {
		return "classic"
	}
	return m.Tier
}

// modernWidth is the picture width of the modern profile on a w×h screen: the whole width for a height of 240
// at that aspect ratio, limited to 240 to 427.
func modernWidth(w, h int) int {
	return min(427, max(240, 240*w/h)) // rounded down, so that the width fits when hd scales by screen height ÷ 240 (426 for 1920×1080)
}

// platformIDs lists the platforms embedded in gw, sorted by name.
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

// defaultPlatform is the device description used when no device is given: classic games run on the G&W, modern
// games on the RG34XX (see platformFor).
const defaultPlatform = "gnw-zelda"

// knownFeatures are the optional feature modules that a device description can list in features. Their source
// is only in the gwgo repository (featureModules in launcher_host.go).
var knownFeatures = []string{"store"}

// platformFor is the default device of a game: if id is empty, it is chosen by profile.
func platformFor(m *manifest, id string) string {
	if id != "" {
		return id
	}
	if m.Tier == "modern" {
		return "rg34xx"
	}
	return defaultPlatform
}

// loadPlatform reads a device description. id is the name of a platform embedded in gw or the path of a .json
// file.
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
	if p.HDMemory < 0 || p.HDMemory > 1024 {
		return nil, fmt.Errorf("device description %s: hd_memory must be 0..1024 (MB)", id)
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

// buttonMask is the logical buttons of this device as a bit mask (testscript.go maps button names to bits).
func (p *platform) buttonMask() uint32 {
	var mask uint32
	for _, b := range p.Buttons {
		mask |= buttonBits[b]
	}
	return mask
}

// hostArgs passes the device parameters to the Host Runtime (port_option in simulator/port.c).
func (p *platform) hostArgs() []string {
	device := p.deviceID()
	args := []string{"--screen", fmt.Sprintf("%dx%d", p.Screen[0], p.Screen[1]), "--buttons", fmt.Sprintf("%x", p.buttonMask()),
		"--game-ram", strconv.FormatUint(uint64(p.GameRAM), 10), "--effects", strconv.Itoa(p.Effects),
		"--draw-budget", strconv.FormatUint(uint64(p.DrawBudget), 10), "--draw-costs", p.DrawCosts, "--device", device}
	if p.EffectsOn != "" {
		args = append(args, "--effects-on", p.EffectsOn)
	}
	if p.DrawLog != "" {
		args = append(args, "--draw-log", p.DrawLog)
	}
	if p.HDMemory != 0 {
		args = append(args, "--hd-memory", strconv.Itoa(p.HDMemory))
	}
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

// platformProblem turns an error from reading a device description into a problem to show to the user.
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

// buildArm cross-compiles the armv7em-dp version of the game and returns the path of the ELF file and the
// converted code.
func buildArm(dir string) (string, *packager.Code, *problem) {
	return buildDevice(dir, deviceTargets["armv7em-dp"])
}

// buildDevice cross-compiles the game for an architecture profile and returns the path of the ELF file and the
// converted code. The output directory is build/arm for armv7em-dp and build/<profile name> for the others.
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
	// For armv7em-dp, gw validate explains each relocation; for other profiles report the error here.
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
