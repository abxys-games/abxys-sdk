package main

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"

	"github.com/abxys-games/abxys-sdk/tools/assets"
	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// manifest is the game.json of a game project (see docs/game-package.md for the format).
type manifest struct {
	Format  int      `json:"format"`
	ID      string   `json:"id"`
	Name    string   `json:"name"`
	NameZh  string   `json:"name_zh"` // name in Simplified Chinese (optional): written to the game package, shown on the website and on handhelds with a Chinese UI
	Version string   `json:"version"`
	ABI     int      `json:"abi"`
	Targets []string `json:"targets"`
	// Profile: "classic" (320×240, also runs on the G&W) or "modern" (height 240, width given by the device,
	// 32-bit color, more buttons), see docs/sdk-and-abi.md.
	Tier    string   `json:"tier"`
	FPS     int      `json:"fps"`
	Buttons []string `json:"buttons"`
	Cover   string   `json:"cover"`
	// Which screen modes the game has (docs/sdk-and-abi.md): pixel is always there unless hd_only is set, "hd"
	// is hd, and each other item is a screen ratio ("4:3", "3:2" or "16:9") that has a native version. Only
	// modern games can have this field.
	Screens []string `json:"screens"`
	// The game has no pixel layer: it only runs on screens where hd or one of its native versions fits, and
	// players cannot switch it to Pixel.
	HDOnly bool `json:"hd_only"`
	// Promotional screenshots, shown in order on the ABXYS page of the game. They are not put in the game
	// package.
	Screenshots []screenshot `json:"screenshots"`
	// Key art: the name of a 3:2 reference image in tests/golden/ (a scene of the game plus its title), used by
	// ABXYS for the game card and the share card. It is not put in the game package.
	Art string `json:"art"`
	// The languages of the game (codes in languageCodes, must include "en"; English only if omitted). gw test
	// checks the logic in each language, and the ABXYS page of the game lists them. They are not put in the
	// game package.
	Languages []string `json:"languages"`
	Memory    struct {
		Heap  string `json:"heap"`
		Stack string `json:"stack"`
		// Heap of a modern game compatible with G&W in its G&W version (optional, same as heap if omitted): the
		// heap that a modern handheld needs for large canvases and caches does not fit in the game area of the
		// G&W.
		GnwHeap string `json:"gnw_heap"`
	} `json:"memory"`
	// Ranked modes and achievements (records.go): written to the record section of the game package and used by
	// ABXYS for leaderboards and achievements.
	Records *records `json:"records"`
	// Online modes (netplay.go): written to the online section of the game package and used for matchmaking.
	// ABXYS tags the game as playable online based on them.
	Netplay *netplay `json:"netplay"`
	// Effects that the system may leave out on slower devices (effects.go).
	Effects *effects `json:"effects"`

	heap, stack uint32
	gnwHeap     uint32 // memory.gnw_heap, 0 if omitted
	dir         string // project directory
}

// tier is the number of the profile (GW_TIER_*, also assets.Tier of the asset compiler).
func (m *manifest) tier() assets.Tier { return tierCode(m.Tier) }

// tierCode converts the name of a profile ("classic", "modern") to its number.
func tierCode(tier string) assets.Tier {
	if tier == "modern" {
		return assets.Modern
	}
	return assets.Classic
}

// gnwCompatible reports whether a modern game is compatible with G&W: armv7em-dp is in targets. On the G&W it
// runs in the classic profile (320 wide, RGB565), so it must also stay within the budget and buttons of the
// G&W, and it has a second package with the G&W code and the assets in classic format (see
// docs/sdk-and-abi.md).
func (m *manifest) gnwCompatible() bool {
	return m.Tier == "modern" && slices.Contains(m.Targets, "armv7em-dp")
}

// heapFor is the heap when the game runs in the profile tier (as from platform.runTier): memory.gnw_heap, if
// given, for a modern game compatible with G&W that runs in the classic profile (the G&W version), and
// memory.heap otherwise.
func (m *manifest) heapFor(tier string) uint32 {
	if m.Tier == "modern" && tier == "classic" && m.gnwHeap != 0 {
		return m.gnwHeap
	}
	return m.heap
}

// screenLayers splits screens into whether the game has hd and which native ratios it has (bits such as
// packager.Screens4x3).
func (m *manifest) screenLayers() (hd bool, ratios uint32) {
	for _, s := range m.Screens {
		if s == "hd" {
			hd = true
		}
		for _, r := range packager.Ratios {
			if s == r.Name {
				ratios |= r.Flag
			}
		}
	}
	return hd, ratios
}

// languages returns the languages of the game (indexes into languageCodes). It is only English if languages is
// omitted.
func (m *manifest) languages() []int {
	if len(m.Languages) == 0 {
		return []int{0}
	}
	var out []int
	for _, l := range m.Languages {
		out = append(out, slices.Index(languageCodes, l))
	}
	return out
}

// screen is the logical resolution as written in the header of the game package: 320×240 for classic, 0×240 for
// modern (the device gives the width).
func (m *manifest) screen() (w, h uint16) {
	if m.Tier == "modern" {
		return 0, 240
	}
	return 320, 240
}

// screenshot is one promotional screenshot: a reference image in tests/golden/ (the name of a snapshot) and a
// caption that tells what it shows.
type screenshot struct {
	Snapshot string            `json:"snapshot"`
	Caption  map[string]string `json:"caption"` // "zh" and "en"
}

// loadManifest reads dir/game.json and checks the fields needed to run.
func loadManifest(dir string) (*manifest, *problem) {
	path := filepath.Join(dir, "game.json")
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, &problem{Code: "project.no_manifest", Message: fmt.Sprintf("cannot read %s: %v", path, err),
			Fix: "run gw in a game project directory, or create one with 'gw new <name>'"}
	}
	var m manifest
	dec := json.NewDecoder(strings.NewReader(string(data)))
	dec.DisallowUnknownFields()
	if err := dec.Decode(&m); err != nil {
		return nil, &problem{Code: "project.bad_manifest", Message: fmt.Sprintf("%s: %v", path, err),
			Fix: "fix game.json; the project's AGENTS.md describes the fields"}
	}
	bad := func(msg string) *problem {
		return &problem{Code: "project.bad_manifest", Message: path + ": " + msg, Fix: "fix game.json"}
	}
	if m.FPS != 30 && m.FPS != 60 {
		return nil, bad(fmt.Sprintf("fps is %d, must be 30 or 60", m.FPS))
	}
	if m.Tier != "classic" && m.Tier != "modern" {
		return nil, bad(fmt.Sprintf("tier is %q, must be \"classic\" or \"modern\"", m.Tier))
	}
	if len(m.Screens) > 0 && m.Tier != "modern" {
		return nil, bad("screens: only modern-tier games can have HD or native screens")
	}
	seen := map[string]bool{}
	for _, s := range m.Screens {
		if seen[s] {
			return nil, bad(fmt.Sprintf("screens: %q is listed twice", s))
		}
		seen[s] = true
		if s != "hd" && !slices.ContainsFunc(packager.Ratios, func(r packager.Ratio) bool { return r.Name == s }) {
			return nil, bad(fmt.Sprintf("screens: %q is not one of \"hd\", \"4:3\", \"3:2\", \"16:9\" "+
				"(native versions are per screen ratio, not per device)", s))
		}
	}
	if hd, ratios := m.screenLayers(); ratios != 0 && !hd {
		return nil, bad("screens: a game with native ratios must also list \"hd\" (handhelds whose screens are under 480 rows use it)")
	}
	if m.HDOnly {
		if hd, _ := m.screenLayers(); !hd {
			return nil, bad("hd_only: the game must list \"hd\" in \"screens\"")
		}
		if m.gnwCompatible() {
			return nil, bad("hd_only: the G&W has no HD screen; remove \"armv7em-dp\" from targets")
		}
	}
	seen = map[string]bool{}
	for _, l := range m.Languages {
		if seen[l] {
			return nil, bad(fmt.Sprintf("languages: %q is listed twice", l))
		}
		seen[l] = true
		if !slices.Contains(languageCodes, l) {
			return nil, bad(fmt.Sprintf("languages: %q is not a language gw knows (%s)", l, strings.Join(languageCodes, ", ")))
		}
	}
	if len(m.Languages) > 0 && !seen["en"] {
		return nil, bad("languages: must include \"en\" (the system shows English when the game lacks its language)")
	}
	if m.heap, err = parseSize(m.Memory.Heap); err != nil {
		return nil, bad("memory.heap: " + err.Error())
	}
	if m.stack, err = parseSize(m.Memory.Stack); err != nil {
		return nil, bad("memory.stack: " + err.Error())
	}
	if m.Memory.GnwHeap != "" {
		if !m.gnwCompatible() {
			return nil, bad("memory.gnw_heap: only a modern-tier game with \"armv7em-dp\" in targets has a G&W version")
		}
		if m.gnwHeap, err = parseSize(m.Memory.GnwHeap); err != nil {
			return nil, bad("memory.gnw_heap: " + err.Error())
		}
	}
	if m.Records != nil {
		if e := m.Records.check(); e != "" {
			return nil, bad(e)
		}
	}
	if m.Netplay != nil {
		if e := m.Netplay.check(); e != "" {
			return nil, bad(e)
		}
	}
	if m.Effects != nil {
		if m.Tier != "modern" {
			return nil, bad("effects: only for modern-tier games; on the classic profile use gw_effects()")
		}
		if e := m.Effects.check(); e != "" {
			return nil, bad(e)
		}
	}
	m.dir = dir
	return &m, nil
}

// parseSize parses sizes such as "256K", "1M" and "4096".
func parseSize(s string) (uint32, error) {
	mult := uint64(1)
	switch {
	case strings.HasSuffix(s, "K"):
		mult, s = 1024, strings.TrimSuffix(s, "K")
	case strings.HasSuffix(s, "M"):
		mult, s = 1024*1024, strings.TrimSuffix(s, "M")
	}
	n, err := strconv.ParseUint(s, 10, 32)
	if err != nil || n*mult > 0xFFFFFFFF {
		return 0, fmt.Errorf("%q is not a size like 256K", s)
	}
	return uint32(n * mult), nil
}
