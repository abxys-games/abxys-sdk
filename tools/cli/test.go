package main

import (
	"bytes"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"github.com/abxys-games/abxys-sdk/tools/packager"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/abxys-games/abxys-sdk/internal/fb"
)

// testFailure 是一条失败：在脚本的哪一行、第几帧、期望什么、实际是什么。
type testFailure struct {
	File     string `json:"file,omitempty"` // 单元测试：检查所在的源文件（可能不是测试文件本身）
	Line     int    `json:"line"`
	Frame    int    `json:"frame"`
	Restarts int    `json:"restarts"`
	Command  string `json:"command"`
	Message  string `json:"message"`
	Expected string `json:"expected,omitempty"`
	Actual   string `json:"actual,omitempty"`
	Image    string `json:"image,omitempty"`
	Golden   string `json:"golden,omitempty"`
	Diff     string `json:"diff,omitempty"`
}

type testCase struct {
	Kind     string        `json:"kind"` // "unit"（tests/*_test.c 里的一个 GW_TEST）或 "script"（tests/*.test）
	Name     string        `json:"name"`
	File     string        `json:"file"`
	Passed   bool          `json:"passed"`
	Frames   int           `json:"frames"`
	Restarts int           `json:"restarts"`
	Updated  []string      `json:"updated"`
	Failures []testFailure `json:"failures"`
	Values   []string      `json:"values"` // print 和 watch 的输出
	Log      []string      `json:"log"`
	// 测试脚本才有：运行中各项资源的最高值（跨过 restart 等重开，取最大的）。
	Peak *testPeak `json:"peak,omitempty"`
	// 各种屏幕里绘制量占预算最多的一次（Peak 只是脚本自己的平台）。
	DrawHighest *drawHighest `json:"draw_highest,omitempty"`
	// 测试脚本的 sheet 命令写出的拼图。
	Sheets []string      `json:"sheets,omitempty"`
	took   time.Duration // 各遍占用处理器核的时间加起来
}

// testPeak 是一个测试脚本运行中资源用量的最高值。
type testPeak struct {
	Draw         uint32 `json:"draw"`          // 一帧里最多的绘制量（单位见 sdk/src/core/gw_render.h）
	DrawFrame    uint32 `json:"draw_frame"`    // 它出现在第几帧
	DrawRestarts int    `json:"draw_restarts"` // 和那时重开过几次
	DrawBudget   uint32 `json:"draw_budget"`   // 平台每帧的绘制预算（已按游戏的帧率换算）
	// 那一帧里最贵的几项。
	DrawParts []drawPart `json:"draw_parts,omitempty"`
	Heap      uint32     `json:"heap"`      // 堆的最高占用（字节，含系统为游戏缓存的图像和音效）
	HeapSize  uint32     `json:"heap_size"` // game.json 声明的堆（G&W 上是 memory.gnw_heap，写了的话）
}

// drawHighest 是一个脚本在各种屏幕上跑过以后，绘制量占预算最多的一帧。
type drawHighest struct {
	Percent int    `json:"percent"`
	Frame   uint32 `json:"frame"`
	On      string `json:"on"` // 哪种屏幕
}

// maxValues 限制 print 和 watch 写进报告的行数。
const maxValues = 2000

type testSummary struct {
	Passed int `json:"passed"`
	Failed int `json:"failed"`
}

type testResult struct {
	Notes   []string    `json:"notes"` // 不影响结果的提示，例如 AGENTS.md 过期
	Project string      `json:"project"`
	Tests   []*testCase `json:"tests"`
	Summary testSummary `json:"summary"`
}

func cmdTest(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("test")
	update := fs.Bool("update", false, "write golden images for snapshots that are missing or differ, instead of failing")
	record := fs.String("record", "", "also write each script's input as a recording DIR/<script>.gwr (scripts without restart, reopen or "+
		"powercut; a script that starts with match is recorded as a match), to replay it with gw replay, gw replay --emu, "+
		"or on a device with gw replay --device and see how long each frame takes there")
	fs.Bool("headless", true, "accepted for compatibility; tests always run headless")
	only := fs.String("only", "", "run only the tests with these names, separated by commas: the file name without .test, or a unit test's name "+
		"(* matches anything); run them all before you are done")
	pos, code, done := parseArgs(fs, "test", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("test")
	res := &testResult{Project: dir, Tests: []*testCase{}, Notes: []string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printTests(w, res) })
	}
	m, p := loadManifest(dir)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	if stale, err := outdatedAgents(dir, m); err == nil && len(stale) > 0 {
		res.Notes = append(res.Notes, fmt.Sprintf("%s %s not what gw %s writes: run 'gw agents' to update the instructions",
			strings.Join(stale, ", "), isAre(len(stale)), Version))
	}
	files, _ := filepath.Glob(filepath.Join(dir, "tests", "*.test"))
	sort.Strings(files)
	units := unitTestSources(dir)
	if len(files) == 0 && len(units) == 0 {
		out.fail(exitFailed, problem{Code: "test.none", Message: "no tests: neither " + filepath.Join(dir, "tests", "*_test.c") + " nor " +
			filepath.Join(dir, "tests", "*.test") + " matches anything",
			Fix: "write unit tests or test scripts under tests/ (see 'gw new' templates for examples)"})
		return finish()
	}
	fmt.Fprintln(stderr, "compiling the game and the tests...")
	assets := &assetCache{dir: dir, paths: map[string]string{}}
	unitAssets, p := assets.get(m.Tier) // 单元测试在游戏默认的设备上运行，按游戏自己的档位
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	add := func(tc *testCase) {
		res.Tests = append(res.Tests, tc)
		if tc.Passed {
			res.Summary.Passed++
			return
		}
		res.Summary.Failed++
		first := tc.Failures[0]
		where := fmt.Sprintf("%s:%d at frame %d", tc.File, first.Line, first.Frame)
		fix := "fix the game, or the test if the new behavior is intended (gw test --update rewrites golden images)"
		if tc.Kind == "unit" {
			where = fmt.Sprintf("%s:%d (%s)", first.File, first.Line, tc.Name)
			fix = "fix the game, or the unit test if the new behavior is intended"
		}
		out.fail(exitFailed, problem{Code: "test.failed", Message: fmt.Sprintf("%s: %s: %s", where, first.Command, first.Message),
			Fix: fix})
	}
	var jobs []testJob
	if len(units) > 0 {
		bin, p := buildUnit(dir, units)
		if p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		js, p := unitTestJobs(dir, bin, m, unitAssets)
		if p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		jobs = append(jobs, js...)
	}
	for _, f := range files {
		jobs = append(jobs, testJob{name: strings.TrimSuffix(filepath.Base(f), ".test"), script: f})
	}
	if *only != "" {
		all := len(jobs)
		if jobs, p = selectTests(jobs, *only); p != nil {
			out.fail(exitUsage, *p)
			return finish()
		}
		res.Notes = append(res.Notes, fmt.Sprintf("ran only %d of %d tests (--only)", len(jobs), all))
	}
	if slices.ContainsFunc(jobs, func(j testJob) bool { return j.script != "" }) {
		bin, p := buildHost(dir, false)
		var repeat string
		if p == nil {
			repeat, p = compileHost(dir, hostRepeat, nil)
		}
		if p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		for i, j := range jobs {
			if j.script != "" {
				jobs[i].run = func() *testCase { return runTestFile(dir, j.script, bin, repeat, m, assets, *update, *record) }
			}
		}
	}
	for _, tc := range runTests(jobs, stderr) {
		add(tc)
	}
	return finish()
}

// testJob 是一个测试：单元测试程序里的一个，或者一个测试脚本（script 是它的文件）。
type testJob struct {
	name, script string
	run          func() *testCase
}

// selectTests 挑出 --only 写的测试。每个名字都要对得上：写错了就列出有哪些。
func selectTests(jobs []testJob, only string) ([]testJob, *problem) {
	picked := make([]bool, len(jobs))
	for _, want := range strings.Split(only, ",") {
		found := false
		like := regexp.MustCompile("^" + strings.ReplaceAll(regexp.QuoteMeta(strings.TrimSpace(want)), `\*`, ".*") + "$") // * 也匹配单元测试名字里的 /
		for i, j := range jobs {
			if like.MatchString(j.name) || strings.HasSuffix(j.name, "/"+strings.TrimSpace(want)) {
				picked[i], found = true, true
			}
		}
		if !found {
			var names []string
			for _, j := range jobs {
				names = append(names, j.name)
			}
			return nil, &problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("no test is named %q", want), Fix: "the tests are: " + strings.Join(names, ", ")}
		}
	}
	var out []testJob
	for i, j := range jobs {
		if picked[i] {
			out = append(out, j)
		}
	}
	return out, nil
}

// cores 限制同时运行的游戏进程：几个处理器核就几个。一个单元测试、脚本的一遍各是一个进程。
var cores = make(chan struct{}, runtime.NumCPU())

// takeCore 等到有空的核，返回的函数交还它，并把占用的时间记进 tc。
func takeCore(tc *testCase) func() {
	cores <- struct{}{}
	start := time.Now()
	return func() {
		tc.took += time.Since(start)
		<-cores
	}
}

// runTests 同时运行全部测试（同时有几个进程见 cores），结果按 jobs 的顺序返回。
// 每完成一个在 say 上写一行（时间是它的各遍加起来的）：测试要几分钟时，看得出跑到哪里了。
func runTests(jobs []testJob, say io.Writer) []*testCase {
	res, done := make([]*testCase, len(jobs)), make(chan int)
	for i := range jobs {
		go func() {
			res[i] = jobs[i].run()
			done <- i
		}()
	}
	for n := range jobs {
		i := <-done
		word := "ok"
		if !res[i].Passed {
			word = "FAILED"
		}
		fmt.Fprintf(say, "[%d/%d] %s %s (%.1f s)\n", n+1, len(jobs), jobs[i].name, word, res[i].took.Seconds())
	}
	return res
}

// unitTestJobs 列出单元测试程序里的全部测试，每个测试单独起一个进程运行（协议见 simulator/unit.c）。
func unitTestJobs(dir, bin string, m *manifest, assets string) ([]testJob, *problem) {
	list := exec.Command(bin, "--list")
	list.Env = hostEnv()
	var stderr bytes.Buffer
	list.Stderr = &stderr
	raw, err := list.Output()
	if err != nil {
		return nil, &problem{Code: "test.unit_failed", Message: fmt.Sprintf("cannot list the unit tests (%v): %s", err,
			strings.TrimSpace(stderr.String())), Fix: "a global constructor in the game or the tests probably crashed"}
	}
	var jobs []testJob
	for _, line := range strings.Split(string(raw), "\n") {
		f := strings.Fields(line)
		if len(f) != 4 || f[0] != "test" {
			continue
		}
		line, _ := strconv.Atoi(f[3])
		jobs = append(jobs, testJob{name: f[1], run: func() *testCase { return runUnitTest(dir, bin, m, assets, f[1], f[2], line) }})
	}
	if len(jobs) == 0 {
		return nil, &problem{Code: "test.none", Message: "tests/*_test.c define no tests",
			Fix: "define tests with GW_TEST(name) { ... } (see <gw/gw_test.h>)"}
	}
	return jobs, nil
}

// relPath 把编译器给出的源文件路径换成相对项目目录的路径。
func relPath(dir, file string) string {
	if rel, err := filepath.Rel(dir, file); err == nil && !strings.HasPrefix(rel, "..") {
		return filepath.ToSlash(rel)
	}
	return filepath.ToSlash(file)
}

func runUnitTest(dir, bin string, m *manifest, assets, id, file string, line int) *testCase {
	tc := &testCase{Kind: "unit", Name: id, File: relPath(dir, file), Updated: []string{}, Failures: []testFailure{},
		Values: []string{}, Log: []string{}}
	defer takeCore(tc)()
	saveDir, err := os.MkdirTemp("", "gw-unit-saves-")
	if err != nil {
		tc.Failures = append(tc.Failures, testFailure{Message: err.Error()})
		return tc
	}
	defer os.RemoveAll(saveDir)
	// 单元测试在游戏默认的设备上运行（现代档的游戏要设备给出画面宽度）。
	args := append(hostArgs(m, m.Tier, assets, saveDir, 1), "--today", strconv.Itoa(testDay))
	if plat, err := loadPlatform(platformFor(m, "")); err == nil {
		args = append(args, plat.hostArgs()...)
	}
	cmd := exec.Command(bin, append(args, "--run", id)...)
	cmd.Env = hostEnv()
	log := &logBuffer{}
	cmd.Stderr = log
	raw, runErr := cmd.Output()
	done := false
	for _, line := range strings.Split(string(raw), "\n") {
		if strings.HasPrefix(line, "done ") {
			done = true
			continue
		}
		if !strings.HasPrefix(line, "fail ") {
			continue
		}
		f := strings.Split(line, "\t")
		for len(f) < 6 {
			f = append(f, "")
		}
		n, _ := strconv.Atoi(strings.TrimPrefix(f[0], "fail "))
		tc.Failures = append(tc.Failures, testFailure{File: relPath(dir, f[1]), Line: n, Command: f[2], Message: f[3],
			Expected: f[4], Actual: f[5]})
	}
	if !done {
		msg := "the test crashed"
		if runErr != nil {
			msg = fmt.Sprintf("the test crashed (%v); the report from AddressSanitizer or UndefinedBehaviorSanitizer is in the log", runErr)
		}
		tc.Failures = append(tc.Failures, testFailure{File: tc.File, Line: line, Command: "GW_TEST(" + id[strings.Index(id, "/")+1:] + ")",
			Message: msg})
	}
	tc.Passed = len(tc.Failures) == 0
	if !tc.Passed {
		tc.Log = log.lines(40)
	}
	return tc
}

func printValues(w io.Writer, tc *testCase) {
	for _, v := range tc.Values {
		fmt.Fprintf(w, "     = %s\n", v)
	}
}

func printTests(w io.Writer, res *testResult) {
	for _, tc := range res.Tests {
		if tc.Kind == "unit" {
			if tc.Passed {
				fmt.Fprintf(w, "PASS %s\n", tc.Name)
				continue
			}
			fmt.Fprintf(w, "FAIL %s\n", tc.Name)
			for _, f := range tc.Failures {
				fmt.Fprintf(w, "     %s:%d: %s\n     %s\n", f.File, f.Line, f.Command, f.Message)
				if f.Expected != "" || f.Actual != "" {
					fmt.Fprintf(w, "     expected %s, actual %s\n", f.Expected, f.Actual)
				}
			}
			for _, l := range tc.Log {
				fmt.Fprintf(w, "     | %s\n", l)
			}
			continue
		}
		if tc.Passed {
			fmt.Fprintf(w, "PASS %s (%d frames%s)\n", tc.Name, tc.Frames, peakText(tc))
			for _, u := range tc.Updated {
				fmt.Fprintf(w, "     wrote %s\n", u)
			}
			for _, s := range tc.Sheets {
				fmt.Fprintf(w, "     sheet %s\n", s)
			}
			printValues(w, tc)
			continue
		}
		fmt.Fprintf(w, "FAIL %s\n", tc.Name)
		if tc.Kind == "script" && tc.Peak != nil && tc.Peak.DrawBudget != 0 {
			fmt.Fprintf(w, "     %s\n", strings.TrimPrefix(peakText(tc), ", "))
		}
		printValues(w, tc)
		for _, f := range tc.Failures {
			fmt.Fprintf(w, "     %s:%d at frame %d: %s\n     %s\n", tc.File, f.Line, f.Frame, f.Command, f.Message)
			if f.Expected != "" || f.Actual != "" {
				fmt.Fprintf(w, "     expected %s, actual %s\n", f.Expected, f.Actual)
			}
			if f.Diff != "" {
				fmt.Fprintf(w, "     actual image %s, diff %s\n", f.Image, f.Diff)
			}
		}
		for _, l := range tc.Log {
			fmt.Fprintf(w, "     | %s\n", l)
		}
	}
	fmt.Fprintf(w, "%d passed, %d failed\n", res.Summary.Passed, res.Summary.Failed)
	for _, n := range res.Notes {
		fmt.Fprintf(w, "note: %s\n", n)
	}
}

// runTestFile 运行一个测试脚本。expect 和 snapshot 失败后继续运行；游戏出错、崩溃或提前退出时停止。
// bin 跑完整的那一遍，repeat（hostRepeat）跑其余的核对。
func runTestFile(dir, file, bin, repeat string, m *manifest, assets *assetCache, update bool, record string) *testCase {
	name := strings.TrimSuffix(filepath.Base(file), ".test")
	rel, _ := filepath.Rel(dir, file)
	tc := &testCase{Kind: "script", Name: name, File: filepath.ToSlash(rel), Updated: []string{}, Failures: []testFailure{}, Values: []string{},
		Log: []string{}}
	src, err := os.ReadFile(file)
	if err != nil {
		tc.Failures = append(tc.Failures, testFailure{Message: err.Error()})
		return tc
	}
	script, err := parseTestScript(tc.File, string(src))
	if err != nil {
		tc.Failures = append(tc.Failures, testFailure{Command: "parse", Message: err.Error()})
		return tc
	}
	plat, err := loadPlatform(platformFor(m, script.platform))
	if err != nil {
		tc.Failures = append(tc.Failures, testFailure{Command: "platform " + script.platform, Message: platformProblem(script.platform, err).Message})
		return tc
	}
	if p := plat.checkTier(m, 0); p != nil {
		tc.Failures = append(tc.Failures, testFailure{Command: "platform " + plat.ID, Message: p.Message})
		return tc
	}
	run := &scriptRun{dir: dir, bin: bin, repeat: repeat, m: m, assets: assets, update: update, record: record, tc: tc, script: script}
	tc.Peak = &testPeak{}
	plat.ScreenMode = script.screen
	if script.ratio != "" {
		if p := plat.useRatio(m, script.ratio); p != nil {
			tc.Failures = append(tc.Failures, testFailure{Command: "screen native " + script.ratio, Message: p.Message})
			return tc
		}
	}
	mode, prob := plat.screenMode(m)
	if prob != nil {
		tc.Failures = append(tc.Failures, testFailure{Command: "screen " + script.screen, Message: prob.Message})
		return tc
	}
	states, ok, queried := run.play(plat, nil)
	ok = checkDrawBudget(tc, tc.Peak, plat.ID) && ok
	tc.Passed = ok
	if !ok {
		return tc
	}
	// 下面各遍只核对，互不影响：列成清单同时运行。原因：一个脚本要跑十来遍，一遍接一遍时，最长的脚本决定要等多久。
	var runs []crossRun
	// 对局：把每个别的真人席位当本机各运行一遍，游戏交出的状态哈希必须相同（逻辑不得读 gw_match.me）。
	if script.usesMatch() && run.checked {
		for _, seat := range script.humanSeats() {
			if seat == 0 {
				continue
			}
			o := *plat
			o.ID = fmt.Sprintf("%s with seat %d as this handheld", plat.ID, seat)
			runs = append(runs, crossRun{&o, &crossCheck{on: plat.ID, me: seat, chains: run.chains}, ""})
		}
	}
	// 画面分几层：这台设备上游戏能用的其他几层各运行一遍，导出的状态必须相同，绘制量不超过预算（画面不比较）。
	for _, other := range plat.supportedModes(m) {
		if other == mode {
			continue
		}
		o := *plat
		o.ID, o.ScreenMode = fmt.Sprintf("%s with the %s screen", plat.ID, screenModes[other]), screenModes[other]
		check := &crossCheck{on: fmt.Sprintf("the %s screen", screenModes[mode]), states: states, peak: &testPeak{},
			why: "the screen mode (pixel, HD or native) may change what is drawn, never the game state"}
		runs = append(runs, crossRun{&o, check, o.ID})
	}
	// 原生按比例分档：游戏做了的每一档（这台设备上没用到的）在正好是那块画布的屏上各运行一遍原生，导出的状态必须相同，
	// 绘制量不超过预算（画面不比较）。
	if _, ratios := m.screenLayers(); ratios != 0 && plat.runTier(m) == "modern" {
		used, _, _, _ := plat.nativeRatio(ratios)
		for _, r := range packager.Ratios {
			if ratios&r.Flag == 0 || (mode == 2 && r == used) {
				continue
			}
			o := *plat
			o.Screen = []int{r.Width, packager.NativeHeight}
			o.ModernWidth = modernWidth(r.Width, packager.NativeHeight)
			o.ID, o.ScreenMode = fmt.Sprintf("%s with the native %s screen", plat.ID, r.Name), "native"
			check := &crossCheck{on: fmt.Sprintf("the %s screen", screenModes[mode]), states: states, peak: &testPeak{},
				why: "the native layout for each screen ratio may change what is drawn, never the game state"}
			runs = append(runs, crossRun{&o, check, o.ID})
		}
	}
	// 现代档：画面宽度只能影响画什么。另外三种宽度下各运行一遍，导出的状态必须相同（画面不比较）。
	if plat.runTier(m) == "modern" {
		for _, w := range modernWidths {
			if w == plat.ModernWidth {
				continue
			}
			other := *plat
			other.ID, other.ModernWidth, other.ScreenMode = fmt.Sprintf("%s at width %d", plat.ID, w), w, ""
			check := &crossCheck{on: fmt.Sprintf("width %d", plat.ModernWidth), states: states,
				why: "the picture width (gw_width()) may change what is drawn, never the game state: keep the playfield and the rules the same on every width"}
			runs = append(runs, crossRun{&other, check, ""})
		}
	}
	// 兼容 G&W 的现代档游戏：在 G&W 上按经典档（宽 320、效果等级 1）再运行一遍，绘制量不超过 G&W 的预算。
	// G&W 版是另一个包、不联网，状态可以不同（例如场地按屏幕收窄），不比导出的状态（docs/sdk-and-abi.md 的“设备差异”）。
	// 脚本按了 G&W 没有的键（X、Y、L1、R1 这些附加的快捷键）时不跑：同样的输入在 G&W 上不会出现。
	gnwChecked := false
	gnw, err := loadPlatform(defaultPlatform)
	if err != nil {
		tc.Failures = append(tc.Failures, testFailure{Message: err.Error()})
		tc.Passed = false
		return tc
	}
	if m.gnwCompatible() && plat.runTier(m) == "modern" && script.pressed()&^gnw.buttonMask() == 0 {
		check := &crossCheck{on: plat.ID, states: states, peak: &testPeak{}, ownPackage: true}
		runs = append(runs, crossRun{gnw, check, gnw.ID + " (the game is G&W compatible)"})
		gnwChecked = true
	}
	// 游戏问过系统语言：语言只能决定画什么字。在 game.json 声明的各语言下（整个脚本都用这一种，
	// 脚本的 language 命令不起作用）再运行一遍，导出的状态必须相同。
	if run.langQueried {
		on := plat.ID + " in en"
		if script.usesLanguage() {
			on = plat.ID + " with the script's language commands"
		}
		for _, l := range m.languages() {
			if l == 0 && !script.usesLanguage() {
				continue // 完整的那次就是英文
			}
			check := &crossCheck{on: on, states: states, fixLang: true, lang: l,
				why: "the system language (gw_language()) may change which strings are drawn, never the game state: keep the rules and the layout of the playfield the same in every language"}
			o := *plat
			o.ID = fmt.Sprintf("%s in %s", plat.ID, languageCodes[l])
			runs = append(runs, crossRun{&o, check, ""})
		}
	}
	// 游戏查询过设备的能力。查询结果只能影响表现：在其他平台上再运行一遍，导出的状态必须相同。
	for _, id := range platformIDs() {
		if !queried || id == plat.ID || (gnwChecked && id == defaultPlatform) {
			continue
		}
		other, err := loadPlatform(id)
		if err != nil || !other.runs(m) || script.pressed()&^other.buttonMask() != 0 {
			continue // 那台设备运行不了这个游戏，或者没有脚本按的键
		}
		check := &crossCheck{on: plat.ID, states: states, ownPackage: other.Profile != plat.Profile,
			why: "what gw_effects() and gw_info() return may change what is drawn or played, never the game state"}
		runs = append(runs, crossRun{other, check, ""})
	}
	tc.Passed = run.cross(runs)
	return tc
}

// crossRun 是脚本完整运行之后的一遍核对。budget 不为空时还检查绘制量不超过那台设备的预算，它是报告里写的设备。
type crossRun struct {
	plat   *platform
	check  *crossCheck
	budget string
}

// cross 同时运行几遍核对，再按清单的顺序看结果，报告里只写第一遍没过的。
func (r *scriptRun) cross(runs []crossRun) bool {
	parts, passed := make([]*testCase, len(runs)), make([]bool, len(runs))
	var wg sync.WaitGroup
	for i, c := range runs {
		wg.Add(1)
		go func() {
			defer wg.Done()
			one := *r
			one.tc = &testCase{Name: r.tc.Name, File: r.tc.File}
			_, passed[i], _ = one.play(c.plat, c.check)
			parts[i] = one.tc
		}()
	}
	wg.Wait()
	for _, p := range parts {
		r.tc.took += p.took
	}
	for i, c := range runs {
		if !passed[i] {
			r.tc.Failures = append(r.tc.Failures, parts[i].Failures...)
			if parts[i].Log != nil {
				r.tc.Log = parts[i].Log
			}
			return false
		}
		if c.budget != "" && !checkDrawBudget(r.tc, c.check.peak, c.budget) {
			return false
		}
	}
	return true
}

// assetMemoryLine 是运行时缓存素材失败的日志（firmware/runtime/api.c；Host Runtime 把 "game: " 换成 "[frame N] "）。
var assetMemoryLine = regexp.MustCompile(`^(?:game: |\[frame \d+\] )((?:no heap left to cache asset|no memory left to cache density \d+ of smooth font|no memory left to cache the HD glyphs of smooth font|cannot load the HD image) .*)$`)

// checkDrawBudget 检查一次运行里绘制量最高的一帧没有超过预算，超了就记一条失败（on 是设备）。
func checkDrawBudget(tc *testCase, p *testPeak, on string) bool {
	if p.DrawBudget == 0 {
		return true
	}
	if percent := int(uint64(p.Draw) * 100 / uint64(p.DrawBudget)); tc.DrawHighest == nil || percent > tc.DrawHighest.Percent {
		tc.DrawHighest = &drawHighest{percent, p.DrawFrame, on}
	}
	if p.Draw <= p.DrawBudget {
		return true
	}
	parts := make([]string, len(p.DrawParts))
	for i, x := range p.DrawParts {
		parts[i] = x.String()
	}
	tc.Failures = append(tc.Failures, testFailure{Frame: int(p.DrawFrame), Restarts: p.DrawRestarts, Command: "draw budget",
		Message: fmt.Sprintf("frame %d draws %d units, over the budget of %d per frame on %s. Most expensive in that frame: %s. Draw less of these "+
			"(smaller, fewer, not blended or rotated), or read gw_info(GW_INFO_DRAW_LAST) and cut effects",
			p.DrawFrame, p.Draw, p.DrawBudget, on, strings.Join(parts, ", ")),
		Expected: fmt.Sprintf("draw <= %d", p.DrawBudget), Actual: fmt.Sprint(p.Draw)})
	if len(tc.Log) == 0 {
		tc.Log = []string{}
	}
	return false
}

// assetCache 按档位编译素材，每个档位只编译一次：兼容 G&W 的游戏在 G&W 上用经典档的素材。
type assetCache struct {
	dir   string
	mu    sync.Mutex // 几个测试同时运行
	paths map[string]string
}

func (c *assetCache) get(tier string) (string, *problem) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if path, ok := c.paths[tier]; ok {
		return path, nil
	}
	path, p := buildAssets(c.dir, tier)
	if p != nil {
		return "", p
	}
	c.paths[tier] = path
	return path, nil
}

// scriptRun 是一个测试脚本的一次或几次运行：先在脚本自己的平台上完整运行，再在其他平台上核对导出的状态。
type scriptRun struct {
	dir, bin, repeat string
	assets           *assetCache
	m                *manifest
	update           bool
	record           string // 不为空时把脚本的输入录成 record/<脚本>.gwr
	tc               *testCase
	script           *testScript
	// 完整的那次运行里游戏问过系统语言：要在 game.json 声明的其他语言下核对。
	langQueried bool
	// 完整的那次运行里，每条 expect 和脚本结束时对局的状态哈希链（gw_match_check），以及游戏交过状态没有。
	chains  []string
	checked bool
}

// crossCheck 是脚本在自己的平台（on）上运行时，每条 expect 和脚本结束时导出的全部状态。
type crossCheck struct {
	on     string
	states []map[string][]byte
	why    string    // 状态不同时，说明规则
	peak   *testPeak // 不为 nil 时记下这次运行的资源最高值（要检查这台设备的预算）
	// fixLang 时整个脚本都用系统语言 lang（GW_LANG_*），脚本的 language 命令不起作用。
	fixLang bool
	lang    int
	// me 不为 0 时这次运行把这个席位当本机（对局），只比对状态哈希链 chains，不比导出的状态。
	me     int
	chains []string
	// ownPackage：这台设备和脚本的平台用不同的包（CPU 档案不同：G&W 和 Linux 掌机），状态可以不同，只要能跑完。
	ownPackage bool
}

// modernWidths 是 gw test 运行现代档的游戏用的四种画面宽度：1:1、4:3、3:2、16:9 的屏幕。
var modernWidths = []int{240, 320, 360, 427}

// stateText 把导出的一项写成给人看的文本。
func stateText(raw []byte, found bool) string {
	if !found {
		return "(not exported)"
	}
	if v, err := intValue(raw); err == nil {
		return fmt.Sprint(v)
	}
	return fmt.Sprintf("(%d bytes) %x", len(raw), raw)
}

// stateDiff 找出两份导出状态里第一项不同的（按名字排序）。
func stateDiff(a, b map[string][]byte) (key, av, bv string, differ bool) {
	keys := map[string]bool{}
	for k := range a {
		keys[k] = true
	}
	for k := range b {
		keys[k] = true
	}
	sorted := make([]string, 0, len(keys))
	for k := range keys {
		sorted = append(sorted, k)
	}
	sort.Strings(sorted)
	for _, k := range sorted {
		x, inA := a[k]
		y, inB := b[k]
		if inA != inB || !bytes.Equal(x, y) {
			return k, stateText(x, inA), stateText(y, inB), true
		}
	}
	return "", "", "", false
}

// play 在 plat 上运行脚本。check 为 nil 时是完整的运行：检查 expect 和 snapshot，返回每条 expect 和结束时的状态；
// 否则只核对这些时刻导出的状态与 check 里的相同（不比较画面，也不写 print 和 watch）。
// queried 表示游戏查询过因设备而异的事（Host Runtime 在导出状态时报告，所以只在 expect、restart 和脚本结束时看得到）。
func (r *scriptRun) play(plat *platform, check *crossCheck) (states []map[string][]byte, passed, queried bool) {
	tc, cmds := r.tc, r.script.cmds
	shadow := check != nil
	fail0 := func(f testFailure) {
		if shadow {
			f.Message = "on " + plat.ID + ": " + f.Message
		}
		tc.Failures = append(tc.Failures, f)
	}
	defer takeCore(tc)()
	saveDir, err := os.MkdirTemp("", "gw-test-saves-")
	if err != nil {
		fail0(testFailure{Message: err.Error()})
		return nil, false, false
	}
	defer os.RemoveAll(saveDir)
	log := &logBuffer{}
	tier := plat.runTier(r.m)
	assets, p := r.assets.get(tier)
	if p != nil {
		fail0(testFailure{Message: p.Message})
		return nil, false, false
	}
	pargs, prob := plat.gameArgs(r.m)
	if prob != nil {
		fail0(testFailure{Message: prob.Message})
		return nil, false, false
	}
	args := append(append(hostArgs(r.m, tier, assets, saveDir, r.script.seed), "--today", strconv.Itoa(testDay)), pargs...)
	var h *hostProc
	language := 0 // 测试脚本的 language 命令换的系统语言，重新开机后还在
	if shadow && check.fixLang {
		language = check.lang
	}
	noteLang := func() {
		if !shadow && h != nil && h.langQueried {
			r.langQueried = true
		}
	}
	var matchArgs []string // 对局中：Host Runtime 的 --match
	start := func() error {
		a := args
		if language != 0 {
			a = append(args[:len(args):len(args)], "--language", languageCodes[language])
		}
		if matchArgs != nil {
			a = append(a[:len(a):len(a)], matchArgs...)
		}
		bin := r.bin
		if shadow {
			bin = r.repeat
		}
		h, err = startHost(bin, a, log)
		if err == nil {
			h.screen = [2]int{plat.Screen[0], plat.Screen[1]}
		}
		return err
	}
	if err := start(); err != nil {
		fail0(testFailure{Message: err.Error()})
		return nil, false, false
	}
	frames, restarts, exited := 0, 0, false
	powercutLine := 0
	// 录制（--record）：每帧的按键和系统事件。重启、重开、断电的脚本录不成一份；开头就是 match 的脚本录成对局
	// （recMatch 是 gw_match 的字节，recFrames 每帧按席位录），中途才开始对局的录不成。
	var recFrames []uint16
	var recMatch []byte
	var recEvents []replayEvent
	recOK := true
	var watching []string
	// show 把导出值写进报告：keys 为空时写全部。
	show := func(keys []string) error {
		st, err := h.state()
		if err != nil {
			return err
		}
		if len(keys) == 0 {
			for k := range st {
				keys = append(keys, k)
			}
			sort.Strings(keys)
		}
		parts := []string{fmt.Sprintf("frame %d:", frames)}
		for _, k := range keys {
			raw, found := st[k]
			switch v, err := intValue(raw); {
			case !found:
				parts = append(parts, k+"=(not exported)")
			case err != nil:
				parts = append(parts, fmt.Sprintf("%s=(%d bytes)", k, len(raw)))
			default:
				parts = append(parts, fmt.Sprintf("%s=%d", k, v))
			}
		}
		if len(tc.Values) < maxValues {
			tc.Values = append(tc.Values, strings.Join(parts, " "))
		}
		return nil
	}
	fail := func(c testCmd, msg, expected, actual string) {
		fail0(testFailure{Line: c.line, Frame: frames, Restarts: restarts, Command: c.text,
			Message: msg, Expected: expected, Actual: actual})
	}
	// collect 记下这个 Host Runtime 进程里各项资源的最高值（重开之前和结束时调用）。
	peak := tc.Peak
	if shadow {
		peak = check.peak
	}
	collect := func() {
		if peak == nil {
			return
		}
		st, err := h.stats()
		if err != nil {
			return
		}
		p := peak
		if st.Draw > p.Draw {
			p.Draw, p.DrawFrame, p.DrawRestarts, p.DrawParts = st.Draw, st.DrawFrame, restarts, st.Parts
		}
		p.DrawBudget, p.HeapSize = st.DrawBudget, st.HeapSize
		p.Heap = max(p.Heap, st.Heap)
	}
	restart := func() error {
		queried = queried || h.queried
		noteLang()
		err := start()
		frames, exited = 0, false
		restarts++
		return err
	}
	// sheet：拼图的名字、每隔几帧截一张、从哪一帧起，以及已经截的。
	var sheetName string
	var sheetEvery, sheetStart int
	var sheetTiles []*fb.Frame
	var sheetLabels []string
	writeSheet := func() {
		if sheetName == "" || shadow {
			sheetName = ""
			return
		}
		outDir := filepath.Join(r.dir, "build", "test")
		_ = os.MkdirAll(outDir, 0o755)
		path := filepath.Join(outDir, tc.Name+"-"+sheetName+".png")
		if err := contactSheet(sheetTiles, sheetLabels).WritePNG(path); err == nil {
			tc.Sheets = append(tc.Sheets, path)
		}
		sheetName, sheetTiles, sheetLabels = "", nil, nil
	}
	// step 运行若干帧；存档时断电则自动重新开机。返回 false 表示出错，已记录失败。
	// 有 watch 时逐帧运行，每帧之后记下导出值。
	var step func(c testCmd, n int, buttons uint32) bool
	// 对局：几个席位、哪些离开了（之后每帧带 0x8000）。
	matchSeats := 0
	var left [maxSeats]bool
	var matchCmd testCmd
	me := 0
	if shadow {
		me = check.me
	}
	step1 := func(c testCmd, n int, buttons uint32) bool {
		if exited {
			fail(c, fmt.Sprintf("the game requested exit at frame %d, it cannot run more frames", frames), "", "")
			return false
		}
		var got int
		var ex bool
		var err error
		var seats []uint16
		if matchSeats > 0 {
			if c.seat >= matchSeats {
				fail(c, fmt.Sprintf("seat %d is not in this match (%d seats)", c.seat, matchSeats), "", "")
				return false
			}
			seats = make([]uint16, matchSeats)
			seats[c.seat] = uint16(buttons)
			for s := range seats {
				if left[s] {
					seats[s] |= 0x8000
				}
			}
			got, ex, err = h.seats(n, seats)
		} else if c.seat != 0 {
			fail(c, fmt.Sprintf("there is only seat 0 outside a match: start one with 'match MODE SEATS' first"), "", "")
			return false
		} else {
			got, ex, err = h.step(n, buttons)
		}
		if err == nil && !shadow {
			for i := 0; i < n; i++ {
				if matchSeats > 0 {
					recFrames = append(recFrames, seats...)
				} else {
					recFrames = append(recFrames, uint16(buttons))
				}
			}
		}
		if errors.Is(err, errPowerCut) {
			powercutLine = 0
			if err := restart(); err != nil {
				fail(c, err.Error(), "", "")
				return false
			}
			return true
		}
		if err != nil {
			fail(c, err.Error(), "", "")
			return false
		}
		frames, exited = got, ex
		return true
	}
	step = func(c testCmd, n int, buttons uint32) bool {
		if len(watching) == 0 && sheetName == "" {
			return step1(c, n, buttons)
		}
		for i := 0; i < n; i++ {
			if !step1(c, 1, buttons) {
				return false
			}
			if len(watching) > 0 {
				if err := show(watching); err != nil {
					fail(c, err.Error(), "", "")
					return false
				}
			}
			if sheetName != "" && (frames-sheetStart)%sheetEvery == 0 && len(sheetTiles) < maxSheet {
				img, err := h.shot()
				if err != nil {
					fail(c, err.Error(), "", "")
					return false
				}
				sheetTiles = append(sheetTiles, img)
				sheetLabels = append(sheetLabels, fmt.Sprintf("frame %d", frames))
			}
		}
		return true
	}
	ok, checksOK := true, true // ok：脚本还能继续运行；checksOK：expect 和 snapshot 都通过
	// same 核对这一时刻导出的状态与脚本自己的平台上相同（完整运行时只记下来）。
	same := func(c testCmd, st map[string][]byte) {
		if !shadow {
			states = append(states, st)
			return
		}
		i := len(states)
		states = append(states, st)
		if !checksOK || i >= len(check.states) || check.me != 0 || check.ownPackage {
			return
		}
		if key, ref, got, differ := stateDiff(check.states[i], st); differ {
			fail(c, fmt.Sprintf("%s is %s here but %s on %s: %s", key, got, ref, check.on, check.why), key+" == "+ref, got)
			checksOK = false
		}
	}
	// chain 在每条 expect 和脚本结束时记下对局的状态哈希链；把别的席位当本机的那几遍逐个比对。
	chainAt := 0
	chain := func(c testCmd) bool {
		if matchSeats == 0 {
			return true
		}
		ms, err := h.match()
		if err != nil {
			fail(c, err.Error(), "", "")
			return false
		}
		got := fmt.Sprintf("%s after %d checks", ms.chain, ms.checks)
		if !shadow {
			r.chains = append(r.chains, got)
			r.checked = r.checked || ms.checks > 0
		} else if check.me != 0 && chainAt < len(check.chains) && got != check.chains[chainAt] && checksOK {
			fail(c, fmt.Sprintf("the state passed to gw_match_check differs when seat %d is this handheld (%s) and when seat 0 is (%s): "+
				"game logic must never read gw_match.me, only drawing may (the camera, the status bar)", check.me, got, check.chains[chainAt]),
				check.chains[chainAt], got)
			checksOK = false
		}
		chainAt++
		return true
	}
	// 脚本里检查声音时，每条 press、hold、wait 开始前清掉之前的记录：expect sound 看的是上一条这样的命令期间播过什么。
	checksSounds := false
	for _, c := range cmds {
		checksSounds = checksSounds || c.op == "sound" || c.op == "nosound"
	}
	var heard []string
	for _, c := range cmds {
		if checksSounds && !shadow && (c.op == "press" || c.op == "hold" || c.op == "wait") {
			heard = nil
			if _, err := h.sounds(); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
				break
			}
		}
		switch c.op {
		case "sound", "nosound":
			if shadow {
				break
			}
			more, err := h.sounds()
			if err != nil {
				fail(c, err.Error(), "", "")
				ok = false
				break
			}
			heard = append(heard, more...)
			played := false
			for _, n := range heard {
				played = played || n == c.name
			}
			list := strings.Join(heard, " ")
			if list == "" {
				list = "(nothing)"
			}
			if c.op == "sound" && !played {
				fail(c, fmt.Sprintf("%s was not played during the last press, hold or wait; played: %s", c.name, list), c.name, list)
				checksOK = false
			} else if c.op == "nosound" && played {
				fail(c, fmt.Sprintf("%s was played during the last press, hold or wait", c.name), "not "+c.name, list)
				checksOK = false
			}
		case "press":
			ok = step(c, 1, c.buttons) && step(c, 1, 0)
		case "hold":
			ok = step(c, c.n, c.buttons)
		case "wait":
			ok = step(c, c.n, 0)
		case "expect":
			if !chain(c) {
				ok = false
				break
			}
			st, err := h.state()
			if err != nil {
				fail(c, err.Error(), "", "")
				ok = false
				break
			}
			same(c, st)
			if shadow {
				break
			}
			raw, found := st[c.key]
			if !found {
				fail(c, fmt.Sprintf("the game never exported %q (call gw_export_int(\"%s\", value) in game_update)", c.key, c.key), "", "")
				checksOK = false
				break
			}
			v, err := intValue(raw)
			if err != nil {
				fail(c, fmt.Sprintf("%q is %d bytes, expect needs an integer of 1, 2, 4 or 8 bytes", c.key, len(raw)), "", "")
				checksOK = false
			} else if !compareInt(v, c.cmp, c.value) {
				fail(c, fmt.Sprintf("%s is %d", c.key, v), fmt.Sprintf("%s %s %d", c.key, c.cmp, c.value), fmt.Sprint(v))
				checksOK = false
			}
		case "snapshot":
			if !shadow {
				checksOK = snapshot(r.dir, tc, c, h, frames, r.update, fail) && checksOK
			}
		case "print":
			if shadow {
				break
			}
			if err := show(c.keys); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
		case "watch":
			if !shadow {
				watching = c.keys
			}
		case "sheet":
			writeSheet()
			if c.name != "" && !shadow {
				sheetName, sheetEvery, sheetStart = c.name, c.n, frames
			}
		case "match":
			idx, mode := r.m.Netplay.mode(c.name)
			if mode == nil {
				fail(c, fmt.Sprintf("game.json's netplay has no mode %q", c.name), "", "")
				ok = false
				break
			}
			perTeam, fits := mode.seatsFit(c.n)
			if !fits {
				fail(c, fmt.Sprintf("%s has %d teams of %d to %d seats, %d seats do not fit", c.name, mode.Teams, mode.TeamSize[0], mode.TeamSize[1], c.n), "", "")
				ok = false
				break
			}
			if humans := c.n - len(c.cpu); humans < mode.MinHumans {
				fail(c, fmt.Sprintf("%s needs at least %d human seats, this match has %d", c.name, mode.MinHumans, humans), "", "")
				ok = false
				break
			}
			cpu := make([]bool, maxSeats)
			for _, s := range c.cpu {
				cpu[s] = true
			}
			if cpu[me] {
				fail(c, fmt.Sprintf("seat %d is a CPU in this match, it cannot be this handheld", me), "", "")
				ok = false
				break
			}
			matchCmd = c
			mb := matchBytes(idx, c.n, perTeam, me, cpu, c.data)
			if len(recFrames) == 0 && recMatch == nil && len(recEvents) == 0 {
				recMatch = mb
			} else {
				recOK = false
			}
			matchArgs = []string{"--match", hex.EncodeToString(mb)}
			_, _ = h.state()
			collect()
			h.kill()
			if err := restart(); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
			matchSeats, left = c.n, [maxSeats]bool{}
		case "leave":
			switch {
			case matchSeats == 0:
				fail(c, "leave works only in a match: start one with 'match MODE SEATS' first", "", "")
				ok = false
			case c.seat >= matchSeats || slices.Contains(matchCmd.cpu, c.seat):
				fail(c, fmt.Sprintf("seat %d is not a human seat of this match", c.seat), "", "")
				ok = false
			default:
				left[c.seat] = true
			}
		case "restart":
			recOK = false
			_, _ = h.state() // 只为了知道这个进程里游戏有没有查询过设备的能力
			collect()
			h.kill()
			if err := restart(); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
		case "reopen":
			recOK = false
			if exited {
				fail(c, "the game already requested exit; reopen starts it again only after a normal exit", "", "")
				ok = false
				break
			}
			collect()
			if err := h.close(); errors.Is(err, errPowerCut) {
				powercutLine = 0 // 退出时存档，写到一半断了电：照样重开
			} else if err != nil {
				fail(c, err.Error(), "", "")
				ok = false
				break
			}
			if err := restart(); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
		case "language":
			if shadow && check.fixLang {
				break
			}
			if !slices.Contains(r.m.languages(), c.n) {
				fail(c, fmt.Sprintf("%s is not in game.json's languages: add it there once the game has it", languageCodes[c.n]), "", "")
				ok = false
				break
			}
			language = c.n
			if err := h.language(c.n); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
		case "menu":
			recEvents = append(recEvents, replayEvent{uint32(len(recFrames)), gwEventMenuClosed})
			if err := h.event(gwEventMenuClosed); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
		case "powercut":
			recOK = false
			if err := h.powercut(c.n); err != nil {
				fail(c, err.Error(), "", "")
				ok = false
			}
			powercutLine = c.line
		}
		if !ok {
			break
		}
	}
	writeSheet()
	if r.record != "" && !shadow && recOK && len(recFrames) > 0 {
		data := encodeReplay(r.m, r.script.seed, testDay, recMatch, recFrames, recEvents)
		path := filepath.Join(r.record, tc.Name+".gwr")
		if err := os.MkdirAll(r.record, 0o755); err != nil || os.WriteFile(path, data, 0o644) != nil {
			fail(testCmd{text: "record"}, "cannot write the recording "+path, "", "")
		}
	}
	if h.dropped > 0 && !shadow {
		fail(testCmd{text: "export_state"}, fmt.Sprintf("%q is the first exported value that did not fit (%d export calls were dropped): "+
			"a game exports at most 256 keys and 16384 bytes in all; export fewer values, or pack related ones into one key",
			h.droppedKey, h.dropped), "", "")
		checksOK = false
	}
	if ok && powercutLine != 0 {
		fail(testCmd{line: powercutLine, text: "powercut"}, "the game did not save after the powercut command, so nothing was cut", "", "")
		ok = false
	}
	if ok {
		end := testCmd{text: "end of script"}
		if chain(end) && matchSeats > 0 && !shadow {
			if ms, err := h.match(); err == nil && ms.ended && len(tc.Values) < maxValues {
				tc.Values = append(tc.Values, fmt.Sprintf("frame %d: match result: places %s, cleared %d, score %d", frames, ms.places, ms.cleared, ms.score))
			}
		}
		if st, err := h.state(); err == nil {
			same(end, st)
		}
		collect()
	}
	if !shadow {
		tc.Frames = frames
		tc.Restarts = restarts
	}
	if ok {
		if err := h.close(); err != nil {
			fail(testCmd{text: "shutdown"}, err.Error(), "", "")
			ok = false
		}
	} else {
		h.kill()
	}
	// 素材缓存不进内存（堆或高清内存满了）：那张图、那个字、那个音效在设备上就画不出、放不出，算失败。
	for _, l := range log.lines(1 << 30) {
		if m := assetMemoryLine.FindStringSubmatch(l); m != nil {
			fail(testCmd{text: "asset cache"}, "on "+plat.ID+": "+m[1]+": raise memory.heap in game.json, or load fewer assets at a time "+
				"(gw_preload_all reads every asset; preload only what this screen mode uses)", "", "")
			checksOK = false
			break
		}
	}
	passed = ok && checksOK
	if !passed {
		tc.Log = log.lines(40)
	}
	noteLang()
	return states, passed, queried || h.queried
}

// intValue 把导出的 1、2、4、8 字节小端整数转成 int64。
func intValue(raw []byte) (int64, error) {
	switch len(raw) {
	case 1:
		return int64(int8(raw[0])), nil
	case 2:
		return int64(int16(binary.LittleEndian.Uint16(raw))), nil
	case 4:
		return int64(int32(binary.LittleEndian.Uint32(raw))), nil
	case 8:
		return int64(binary.LittleEndian.Uint64(raw)), nil
	}
	return 0, errors.New("not an integer")
}

// snapshot 把当前画面与基准图比较；update 时改为写基准图。
func snapshot(dir string, tc *testCase, c testCmd, h *hostProc, frames int, update bool,
	fail func(testCmd, string, string, string)) bool {
	if frames == 0 {
		fail(c, "no frame has been drawn yet; put 'wait 1' (or another command that runs frames) before the snapshot", "", "")
		return false
	}
	got, err := h.shot()
	if err != nil {
		fail(c, err.Error(), "", "")
		return false
	}
	golden := filepath.Join(dir, "tests", "golden", c.name+".png")
	want, err := fb.ReadPNG(golden)
	var d fb.Diff
	if err == nil {
		d, err = fb.Compare(want, got)
	}
	if err == nil && d.Count == 0 {
		return true
	}
	if update {
		if err := os.MkdirAll(filepath.Dir(golden), 0o755); err != nil {
			fail(c, err.Error(), "", "")
			return false
		}
		if err := got.WritePNG(golden); err != nil {
			fail(c, err.Error(), "", "")
			return false
		}
		tc.Updated = append(tc.Updated, filepath.ToSlash(golden))
		return true
	}
	outDir := filepath.Join(dir, "build", "test")
	_ = os.MkdirAll(outDir, 0o755)
	actual := filepath.Join(outDir, tc.Name+"-"+c.name+".actual.png")
	_ = got.WritePNG(actual)
	if os.IsNotExist(err) || want == nil {
		fail(c, fmt.Sprintf("no golden image %s (run 'gw test --update' to create it, then look at it)", golden), "", "")
		tc.Failures[len(tc.Failures)-1].Image = actual
		return false
	}
	if err != nil {
		fail(c, err.Error(), "", "")
		return false
	}
	diff := filepath.Join(outDir, tc.Name+"-"+c.name+".diff.png")
	_ = fb.DiffImage(want, got).WritePNG(diff)
	fail(c, fmt.Sprintf("%d pixels differ from %s, first at (%d, %d)", d.Count, golden, d.FirstX, d.FirstY), "", "")
	f := &tc.Failures[len(tc.Failures)-1]
	f.Image, f.Golden, f.Diff = actual, golden, diff
	return false
}

// peakText 是测试报告里资源用量的一句话：各种屏幕里每帧绘制量占预算最多的一次，和堆的最高占用。
func peakText(tc *testCase) string {
	p, d := tc.Peak, tc.DrawHighest
	if p == nil || d == nil {
		return ""
	}
	return fmt.Sprintf(", draw peak %d%% of budget at frame %d on %s, heap peak %d of %d bytes", d.Percent, d.Frame, d.On, p.Heap, p.HeapSize)
}
