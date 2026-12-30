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

// The game development instructions for AI agents (templates/common/). gw new and gw agents both generate them with
// renderTemplate, so after an upgrade of gw, gw agents writes exactly what a new project would get.
// CLAUDE.md and GEMINI.md only refer to AGENTS.md; Codex, Qwen Code and Cursor read AGENTS.md themselves.
// AGENTS.md holds only what every game needs; the topics are in guide/ and are read when they come up. Reason: Codex
// reads at most 32 KB of AGENTS.md at the start and never sees the rest.
var agentFiles = []string{"AGENTS.md", "CLAUDE.md", "GEMINI.md", "guide/assets.md", "guide/design.md", "guide/gnw.md", "guide/handheld.md", "guide/kit.md",
	"guide/online.md", "guide/publish.md", "guide/records.md", "guide/screens.md", "guide/tests.md"}

// drawCosts tells the AI what each kind of drawing costs, for the main device of each profile (the G&W for classic, the
// RG34XX for modern). The numbers come from gwr_costs_table in sdk/src/core/gw_render.c; when that table changes, change
// this too (TestAgentsDrawCosts checks it).
var drawCosts = map[string]string{
	"classic": "On the G&W (1 is one pixel of opaque fill), roughly: 100 per draw call; clearing and opaque fills 1 per pixel, translucent fills 6; " +
		"sprites 3 per pixel; scaled or rotated images 3 per pixel of their bounding box plus 16 per pixel drawn; antialiased shapes (`gw_fill_shape`) " +
		"2 per pixel plus 225 per pixel of the width and height of their bounding box (small shapes cost mostly at the edges), gradients and glow about " +
		"50 more per pixel; smooth text 16 per pixel; one-pixel lines about 16 per pixel; tile layers 4 per pixel plus 34 for every row of each tile, " +
		"17 per row for empty cells.",
	"modern": "On the RG34XX, counted in physical pixels of the screen in both hd and native (1 is one physical pixel of opaque fill): 32 per draw call; " +
		"clearing (`gw_clear`) 0.25 per pixel; rectangles (`gw_fill_rect`) 1, also when translucent; hd images (`@2x` PNGs) at their original size 2, " +
		"also when blended; hd canvases at their original size 0.25, blended or with a color key 1, so draw a background that doesn't move into a " +
		"canvas and draw that; images that are flipped, tinted, scaled or rotated 2, blended 6, rotated ones by their bounding box, with smooth scaling " +
		"(`GW_DRAW_SMOOTH`) 7, blended 12; an image or canvas lit with a normal map (`gw_image_lit`) half a unit more per pixel and another half for every light (a lamp counts only where it reaches); shapes (`gw_fill_shape`) 4 per pixel of their bounding box, 6 with a gradient, soft edge or border; smooth " +
		"text 2 per pixel of each character's box, and far more with an outline: 4 times as much for an outline 1 physical pixel wide, 6 times for 2, " +
		"10 times for 4, so outline only titles and a few numbers, and use an image for anything wide. Use clearing and rectangles for large areas, and " +
		"shapes where rounded corners and curves can be seen: the bounding box of a diagonal line across the screen, or of a circle that fills it, is the whole screen.",
}

// screensOfBudget says how many opaque fills of the whole screen the budget is worth: 320x240 in the classic profile,
// the native canvases in the modern one, where the number of pixels depends on the ratio.
func screensOfBudget(tier string, budget uint32) string {
	layers := func(w, h int) string { return strconv.FormatFloat(float64(budget*10/uint32(w*h))/10, 'f', -1, 64) }
	if tier != "modern" {
		return fmt.Sprintf("%d opaque fills of the whole screen", budget/(320*240))
	}
	var each []string
	for _, r := range packager.Ratios {
		each = append(each, fmt.Sprintf("%s in %s (%d×%d)", layers(r.Width, packager.NativeHeight), r.Name, r.Width, packager.NativeHeight))
	}
	return "this many opaque fills of the native canvas: " + strings.Join(each, ", ") + ". The budget is the same for every ratio, so check the widest one first"
}

// renderTemplate fills in the placeholders of a template file: the name and id of the game, its profile and the budgets
// of that profile (tier is the one in the manifest).
func renderTemplate(data []byte, name, id, tier string) ([]byte, error) {
	plat, err := loadPlatform(tierPlatform[tier])
	if err != nil {
		return nil, err
	}
	gnw, err := loadPlatform(defaultPlatform) // the budgets in guide/gnw.md
	if err != nil {
		return nil, err
	}
	gnwCosts := "For what each kind of drawing costs, see the draw budget in `AGENTS.md`"
	if tier == "modern" {
		gnwCosts = "The costs differ from modern handhelds. " + strings.TrimSuffix(drawCosts["classic"], ".")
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

// agentsFor generates the instruction files (agentFiles) that the project should have now.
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

// outdatedAgents lists the instruction files in the project that are missing or differ from what this gw generates.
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

// noTitle drops the first line: the title is the name of the game, and a new name does not make the instructions outdated.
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
	Stale   []string `json:"stale"`   // files that differ from this gw
	Written []string `json:"written"` // files written now (empty with --check)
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
