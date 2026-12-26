package main

import (
	"bytes"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"strings"

	"github.com/abxys-games/abxys-sdk"
	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// 写给 AI 的游戏开发指令（templates/common/）。gw new 和 gw agents 都用 renderTemplate 生成，
// 所以 gw 升级后，gw agents 生成的内容和新建项目的完全相同。
// CLAUDE.md 和 GEMINI.md 只引用 AGENTS.md；Codex、Qwen Code、Cursor 自己就读 AGENTS.md。
// AGENTS.md 只放每款游戏都要的，专题在 guide/ 里，用到时再读。原因：Codex 开始时最多读 32KB 的 AGENTS.md，多出来的读不到。
var agentFiles = []string{"AGENTS.md", "CLAUDE.md", "GEMINI.md", "guide/assets.md", "guide/design.md", "guide/gnw.md", "guide/handheld.md", "guide/kit.md",
	"guide/online.md", "guide/publish.md", "guide/records.md", "guide/tests.md"}

// drawCosts 是各种画法的开销，写给 AI 看：按档位的主要设备（经典档 G&W，现代档 RG34XX）。数字出自
// sdk/src/core/gw_render.c 的 gwr_costs_table，改了那张表就改这里（TestAgentsDrawCosts 核对）。
var drawCosts = map[string]string{
	"classic": "G&W 上（1 是不透明填充的一个像素）大致是：每次绘制调用约 100；清屏、不透明填充每像素 1，半透明填充 6；精灵每像素 3；" +
		"旋转缩放的图像按外接矩形每像素 3，画到的每像素再加 16；抗锯齿的形状（`gw_fill_shape`）每像素 2，外接矩形的宽加高每像素再加 225" +
		"（小的形状主要贵在边上），渐变、柔光每像素再加约 50；平滑字每像素 16；一像素的线每像素约 16；瓦片层每像素 4，每块瓦片的每一行再加 34，" +
		"空格子每行 17。",
	"modern": "RG34XX 上按屏幕的物理像素算（高清和原生都是；1 是不透明填充的一个物理像素）：每次绘制调用 32；清屏（`gw_clear`）每像素 0.25；" +
		"矩形（`gw_fill_rect`）每像素 1，半透明也是 1；图像每像素 2，半透明混合 6，旋转按外接矩形算，平滑缩放（`GW_DRAW_SMOOTH`）7、混合时 12；" +
		"形状（`gw_fill_shape`）按外接矩形每像素 4，有渐变、柔边或边框时 6；平滑字每个字的方格每像素 2，加描边贵得多：描边宽 1 个物理像素时是不描边的 4 倍，2 像素 6 倍，4 像素 10 倍，" +
		"所以描边只给标题和几个数字，写得宽的改用素材图。" +
		"所以大块的底色用清屏和矩形，形状留给看得出圆角和弧线的东西；一条横贯全屏的斜线、一个铺满全屏的圆，外接矩形就是整屏。",
}

// screensOfBudget 说预算约等于几层整屏的不透明填充：经典档是 320×240；现代档按原生画布，各比例的像素不一样多。
func screensOfBudget(tier string, budget uint32) string {
	layers := func(w, h int) string { return strconv.FormatFloat(float64(budget*10/uint32(w*h))/10, 'f', -1, 64) }
	if tier != "modern" {
		return fmt.Sprintf(" %d 层整屏的不透明填充", budget/(320*240))
	}
	var each []string
	for _, r := range packager.Ratios {
		each = append(each, fmt.Sprintf("%s（%d×%d）是 %s 层", r.Name, r.Width, packager.NativeHeight, layers(r.Width, packager.NativeHeight)))
	}
	return "这么多层整屏的不透明填充：原生 " + strings.Join(each, "，") + "。预算不随比例变，最宽的一档最紧，先看它"
}

// renderTemplate 把模板文件里的占位符换成游戏的名字、id、档位和档位的预算（tier 是清单里的档位）。
func renderTemplate(data []byte, name, id, tier string) ([]byte, error) {
	plat, err := loadPlatform(tierPlatform[tier])
	if err != nil {
		return nil, err
	}
	gnw, err := loadPlatform(defaultPlatform) // “兼容 G&W”一节的预算
	if err != nil {
		return nil, err
	}
	gnwCosts := "各种画法的开销见上面的绘制预算"
	if tier == "modern" {
		gnwCosts = "开销和现代掌机不同，" + strings.TrimSuffix(drawCosts["classic"], "。")
	}
	repl := strings.NewReplacer("{{NAME}}", name, "{{ID}}", id, "{{TIER}}", tier,
		"{{GNW_GAME_RAM_KB}}", strconv.FormatUint(uint64(gnw.GameRAM/1024), 10),
		"{{GNW_DRAW_BUDGET}}", strconv.FormatUint(uint64(gnw.DrawBudget), 10),
		"{{GAME_RAM_KB}}", strconv.FormatUint(uint64(plat.GameRAM/1024), 10),
		"{{MAX_STACK_KB}}", strconv.FormatUint(uint64(plat.MaxStack/1024), 10),
		"{{DRAW_BUDGET}}", strconv.FormatUint(uint64(plat.DrawBudget), 10),
		"{{DRAW_SCREENS}}", screensOfBudget(tier, plat.DrawBudget), "{{DRAW_COSTS}}", drawCosts[tier], "{{GNW_DRAW_COSTS}}", gnwCosts)
	return []byte(repl.Replace(string(data))), nil
}

// agentsFor 生成项目当前应有的指令文件（agentFiles）。
func agentsFor(m *manifest) (map[string][]byte, error) {
	out := map[string][]byte{}
	for _, f := range agentFiles {
		data, err := gwgo.Templates.ReadFile("templates/common/" + f)
		if err != nil {
			return nil, err
		}
		if out[f], err = renderTemplate(data, m.Name, m.ID, m.Tier); err != nil {
			return nil, err
		}
	}
	return out, nil
}

// outdatedAgents 列出项目里与当前 gw 生成的内容不同（或缺失）的指令文件。
func outdatedAgents(dir string, m *manifest) ([]string, error) {
	want, err := agentsFor(m)
	if err != nil {
		return nil, err
	}
	var stale []string
	for _, f := range agentFiles {
		got, err := os.ReadFile(filepath.Join(dir, f))
		if err != nil || !bytes.Equal(noTitle(got), noTitle(want[f])) {
			stale = append(stale, f)
		}
	}
	return stale, nil
}

// noTitle 去掉第一行：标题是游戏的名字，改了名字不算指令过期。
func noTitle(b []byte) []byte {
	_, rest, _ := bytes.Cut(b, []byte("\n"))
	return rest
}

func isAre(n int) string {
	if n == 1 {
		return "is"
	}
	return "are"
}

type agentsResult struct {
	Project string   `json:"project"`
	Check   bool     `json:"check"`
	Stale   []string `json:"stale"`   // 与当前 gw 不同的文件
	Written []string `json:"written"` // 本次写入的文件（--check 时为空）
}

func cmdAgents(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("agents")
	check := fs.Bool("check", false, "only report whether AGENTS.md, CLAUDE.md, GEMINI.md and guide/ are current; exit 1 if not")
	pos, code, done := parseArgs(fs, "agents", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("agents")
	res := &agentsResult{Project: dir, Check: *check, Stale: []string{}, Written: []string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			switch {
			case len(res.Written) > 0:
				fmt.Fprintf(w, "updated %s to gw %s\n", strings.Join(res.Written, ", "), Version)
			case len(res.Stale) == 0:
				fmt.Fprintf(w, "AGENTS.md, CLAUDE.md, GEMINI.md and guide/ are current (gw %s)\n", Version)
			}
		})
	}
	m, p := loadManifest(dir)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	want, err := agentsFor(m)
	if err != nil {
		out.fail(exitInternal, problem{Code: "internal.template", Message: err.Error()})
		return finish()
	}
	stale, _ := outdatedAgents(dir, m)
	res.Stale = append(res.Stale, stale...)
	if *check {
		if len(stale) > 0 {
			out.fail(exitFailed, problem{Code: "agents.outdated",
				Message: fmt.Sprintf("%s %s not what gw %s writes", strings.Join(stale, ", "), isAre(len(stale)), Version),
				Fix:     "run 'gw agents' in the project to rewrite them"})
		}
		return finish()
	}
	for _, f := range stale {
		dst := filepath.Join(dir, filepath.FromSlash(f))
		err := os.MkdirAll(filepath.Dir(dst), 0o755)
		if err == nil {
			err = os.WriteFile(dst, want[f], 0o644)
		}
		if err != nil {
			out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
			return finish()
		}
		res.Written = append(res.Written, f)
	}
	return finish()
}
