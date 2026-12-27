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

// Same as in sdk/include/gw/gw_common.h (compared by a test).
const (
	abiMajor = 2
	abiMinor = 17
)

// Functions of the system math library whose results depend on the implementation (see docs/sdk-and-abi.md).
// sqrt, floor, fabs and others with exact results that are the same on every platform are not included.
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

// tierPlatform is the device whose budget a game of this profile is checked against: the G&W for classic and
// the RG34XX for modern (its budget is the budget of the modern profile, see docs/sdk-and-abi.md).
var tierPlatform = map[string]string{"classic": "gnw-zelda", "modern": "rg34xx"}

var semver = regexp.MustCompile(`^(\d+)\.(\d+)\.(\d+)$`)

// memoryReport is the memory that one build of the game (for the architecture profile Target) uses on its
// device.
type memoryReport struct {
	Target      string `json:"target"`
	Platform    string `json:"platform"`
	Relocations int    `json:"relocations"`
	Code        uint32 `json:"code"`  // code and initialized data
	BSS         uint32 `json:"bss"`   // data cleared to zero
	Heap        uint32 `json:"heap"`  // heap declared in game.json
	Total       uint32 `json:"total"` // the sum of these three, taken from the game area
	Budget      uint32 `json:"budget"`
	Stack       uint32 `json:"stack"`
	MaxStk      uint32 `json:"max_stack"`
}

type validateResult struct {
	Project string          `json:"project"`
	Memory  []*memoryReport `json:"memory"` // one for each architecture profile in targets
}

// targetPlatform is the device whose budget the code for an architecture profile is checked against: the G&W
// for armv7em-dp and the RG34XX for aarch64.
var targetPlatform = map[string]string{"armv7em-dp": "gnw-zelda", "aarch64": "rg34xx"}

// validated is what is needed to build the package after validation.
type validated struct {
	m      *manifest
	code   map[string]*packager.Code // by architecture profile
	header packager.Header
}

// validateProject compiles and checks the game and records the problems it finds in out.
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

	// Manifest
	for _, p := range placeholders(dir, "game.json", "validate.placeholder") {
		out.fail(exitFailed, p)
	}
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
	// Every picture under assets/ is packed as an asset. A cover there would be in the package twice, and a
	// game that uses gw_preload_all would also load it into its heap.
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

	// Compile for every architecture profile in targets, check relocations and the system math library, and
	// check memory against the device of that profile. In this way a modern game compatible with G&W is held to
	// the budgets of both the RG34XX and the G&W.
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
			heap = m.heapFor("classic") // a modern game compatible with G&W: the heap of its G&W version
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

// Promotional screenshots (screenshots in game.json): taken from the reference images of the tests, at most 8,
// each with a caption in Chinese and English. Reason: screenshots should show the different main features of
// the game. Taken from reference images, they are what the game really looks like, and gw test points out when
// they need an update after the game changes. This check only catches pictures that are almost identical and
// repeated captions: pixel art has large areas of the same background, so even different screens may differ in
// only 1% of their pixels. That each one shows a different feature is left to the rules in guide/publish.md and a look
// at the pictures before publishing.
const (
	maxScreenshots   = 8
	maxCaptionRunes  = 50
	minShotDifferent = 0.005 // at least 0.5% of the pixels differ between two screenshots
)

func checkScreenshots(dir string, shots []screenshot) []string {
	var errs []string
	if len(shots) > maxScreenshots {
		errs = append(errs, fmt.Sprintf("%d screenshots, at most %d", len(shots), maxScreenshots))
	}
	frames := make([]*fb.Frame, len(shots))
	seen := map[string]bool{}
	captions := map[string]string{} // caption → screenshot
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

// Key art (art in game.json): a 3:2 reference image at least 720 wide. Reason: the game cards and share cards
// on the website are large 3:2 pictures. Anything under 720 wide is blurry when enlarged, and any other ratio
// would have to be cropped. That it shows no menu or score is left to the rules in guide/publish.md and a look at the
// picture before publishing.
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

// differentPixels is the fraction of pixels that differ between two pictures. Pictures of different sizes
// differ completely.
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
