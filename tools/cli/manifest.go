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

// manifest 是游戏项目的 game.json（格式见 docs/game-package.md）。
type manifest struct {
	Format  int      `json:"format"`
	ID      string   `json:"id"`
	Name    string   `json:"name"`
	NameZh  string   `json:"name_zh"` // 简体中文的名字（可选）：写进游戏包，中文界面的掌机和网站显示它
	Version string   `json:"version"`
	ABI     int      `json:"abi"`
	Targets []string `json:"targets"`
	// 档位："classic"（320×240，G&W 也能运行）或 "modern"（高 240、宽度由设备给出，32 位颜色，更多按键），
	// 见 docs/sdk-and-abi.md 的“档位”。
	Tier    string   `json:"tier"`
	FPS     int      `json:"fps"`
	Buttons []string `json:"buttons"`
	Cover   string   `json:"cover"`
	// 画面做了哪几层（docs/sdk-and-abi.md 的“画面分三层”）：像素一层总是有；"hd" 是高清；其余每项是一款设备的 id，
	// 表示做了这款的专属版（原生模式）。只有现代档的游戏能写。
	Screens []string `json:"screens"`
	// 宣传截图：ABXYS 的游戏页按顺序展示，不进游戏包。
	Screenshots []screenshot `json:"screenshots"`
	// 主视觉：tests/golden/ 里一张 3:2 的基准图的名字（游戏场景加标题字），ABXYS 的游戏卡片和分享卡片用它；不进游戏包。
	Art string `json:"art"`
	// 游戏做了哪些语言（languageCodes 里的码，要有 "en"；不写就是只有英文）：gw test 在各语言下核对逻辑，
	// ABXYS 的游戏页写着；不进游戏包。
	Languages []string `json:"languages"`
	Memory    struct {
		Heap  string `json:"heap"`
		Stack string `json:"stack"`
		// 兼容 G&W 的现代档游戏在 G&W 版里的堆（可选，不写就是 heap）：现代掌机上大块的画布、缓存要的堆，G&W 的游戏区放不下。
		GnwHeap string `json:"gnw_heap"`
	} `json:"memory"`
	// 上榜的模式和成就（records.go）：写进游戏包的纪录段，ABXYS 的榜单和成就按它来。
	Records *records `json:"records"`
	// 联网模式（netplay.go）：写进游戏包的联网段，在线对战按它匹配，ABXYS 据此给游戏打“在线对战”的标签。
	Netplay *netplay `json:"netplay"`

	heap, stack uint32
	gnwHeap     uint32 // memory.gnw_heap，没写是 0
	dir         string // 项目目录
}

// tier 是档位的编号（GW_TIER_*，也是素材编译器的 assets.Tier）。
func (m *manifest) tier() assets.Tier { return tierCode(m.Tier) }

// tierCode 把档位的名字（"classic"、"modern"）换成编号。
func tierCode(tier string) assets.Tier {
	if tier == "modern" {
		return assets.Modern
	}
	return assets.Classic
}

// gnwCompatible 是现代档的游戏兼容 G&W：targets 里写了 armv7em-dp。它在 G&W 上按经典档运行（宽 320、RGB565），
// 所以也要守 G&W 的预算和按键，游戏包里多一份 G&W 的代码和经典档格式的素材（见 docs/sdk-and-abi.md 的“兼容 G&W”）。
func (m *manifest) gnwCompatible() bool {
	return m.Tier == "modern" && slices.Contains(m.Targets, "armv7em-dp")
}

// heapFor 是游戏按 tier 档位运行时的堆（tier 同 platform.runTier）：兼容 G&W 的现代档游戏按经典档运行（G&W 版）时
// 用 memory.gnw_heap（写了的话），其余用 memory.heap。
func (m *manifest) heapFor(tier string) uint32 {
	if m.Tier == "modern" && tier == "classic" && m.gnwHeap != 0 {
		return m.gnwHeap
	}
	return m.heap
}

// screenLayers 拆开 screens：做没做高清，做了哪几档原生（packager.Screens4x3 等的位）。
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

// languages 是游戏做了的语言（languageCodes 的下标），不写 languages 时只有英文。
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

// screen 是画面的逻辑分辨率写进游戏包文件头的样子：经典档 320×240，现代档 0×240（宽度由设备给出）。
func (m *manifest) screen() (w, h uint16) {
	if m.Tier == "modern" {
		return 0, 240
	}
	return 320, 240
}

// screenshot 是一张宣传截图：tests/golden/ 里的一张基准图（snapshot 的名字），加一句说明它展示了什么。
type screenshot struct {
	Snapshot string            `json:"snapshot"`
	Caption  map[string]string `json:"caption"` // "zh" 和 "en"
}

// loadManifest 读 dir/game.json，检查运行所需的字段。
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
	m.dir = dir
	return &m, nil
}

// parseSize 解析 "256K"、"1M"、"4096" 这样的大小。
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
