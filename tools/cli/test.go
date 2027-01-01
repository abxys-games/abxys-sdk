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

// testFailure is one failure: the line of the script, the frame, what was expected and what was found.
type testFailure struct {
	File     string `json:"file,omitempty"` // unit tests: the source file with the check (may not be the test file itself)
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
	Kind     string        `json:"kind"` // "unit" (one GW_TEST in tests/*_test.c), "script" (tests/*.test) or "online" (match_check.go)
	Name     string        `json:"name"`
	File     string        `json:"file"`
	Passed   bool          `json:"passed"`
	Frames   int           `json:"frames"`
	Restarts int           `json:"restarts"`
	Updated  []string      `json:"updated"`
	Failures []testFailure `json:"failures"`
	Values   []string      `json:"values"` // output of print and watch
	Log      []string      `json:"log"`
	// Only for test scripts: the highest use of each resource in the run (the maximum across restart and other
	// reopening).
	Peak *testPeak `json:"peak,omitempty"`
	// The run on any screen that used the largest part of the draw budget (Peak is only for the script's own
	// platform).
	DrawHighest *drawHighest `json:"draw_highest,omitempty"`
	// The frame on any screen that changed a large canvas most often after it was drawn to the screen (see canvasNote).
	CanvasAgain *canvasAgain `json:"canvas_again,omitempty"`
	// What the effects declared in game.json really cost on the script's own platform.
	Effects []effectUse `json:"effects,omitempty"`
	// How the script ran on its own platform and on the device of --platform.
	Devices []deviceUse `json:"devices,omitempty"`
	// Sheets written by the sheet command of the test script.
	Sheets []string      `json:"sheets,omitempty"`
	took   time.Duration // processor time of all runs added together
}

// testPeak is the highest resource use while a test script ran.
type testPeak struct {
	Draw         uint32 `json:"draw"`          // highest draw cost of a frame (see sdk/src/core/gw_render.h for the unit)
	DrawFrame    uint32 `json:"draw_frame"`    // the frame where it occurred
	DrawRestarts int    `json:"draw_restarts"` // and how many times the game had restarted by then
	DrawBudget   uint32 `json:"draw_budget"`   // draw budget of the platform per frame (already converted to the frame rate of the game)
	// The most expensive items of that frame.
	DrawParts []drawPart `json:"draw_parts,omitempty"`
	Heap      uint32     `json:"heap"`              // highest heap use in bytes, including images and sounds the system caches for the game
	HeapSize  uint32     `json:"heap_size"`         // heap declared in game.json (on the G&W: memory.gnw_heap, if given)
	HD        uint32     `json:"hd,omitempty"`      // highest HD memory use (HD canvases, HD images, smooth glyphs); omitted when not used
	HDSize    uint32     `json:"hd_size,omitempty"` // size of HD memory
	// How many times an HD image was read from the package. Each takes time on the device; an image that is closed and drawn
	// again is only read again if its space was needed.
	HDReads uint32 `json:"hd_reads,omitempty"`
	// For checkEffects: the declared effects that are on, and how many pixels one layer has.
	effectsOn, pixels uint32
	// For canvasAgain.
	redrawn, redrawnFrame uint32
}

// canvasAgain is how often one frame changed a large canvas that it had already drawn to the screen.
type canvasAgain struct {
	Times uint32 `json:"times"`
	Frame uint32 `json:"frame"`
	On    string `json:"on"` // which screen
}

// drawHighest is the frame that used the largest part of the draw budget after a script has run on all the
// screens.
type drawHighest struct {
	Percent int    `json:"percent"`
	Frame   uint32 `json:"frame"`
	On      string `json:"on"` // which screen
}

// maxValues limits the number of lines that print and watch write to the report.
const maxValues = 2000

type testSummary struct {
	Passed int `json:"passed"`
	Failed int `json:"failed"`
}

type testResult struct {
	Notes   []string    `json:"notes"` // notes that do not affect the result, for example that AGENTS.md is out of date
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
	device := fs.String("platform", "", "compare each test script on its own platform and on this device (a name or a profile.json): the exported "+
		"state must be the same; the report has how much of the draw budget each one uses and where effects are cut to stay within it. "+
		"The other checks are left out, so run the tests without it before you are done")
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
	var other *platform
	if *device != "" {
		var err error
		if other, err = loadPlatform(*device); err != nil {
			out.fail(exitUsage, platformProblem(*device, err))
			return finish()
		}
		if p := other.checkTier(m, 0); p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		res.Notes = append(res.Notes, "only compared the scripts with "+other.ID+" (--platform)")
	}
	if stale, err := outdatedAgents(dir, m); err == nil && len(stale) > 0 {
		res.Notes = append(res.Notes, fmt.Sprintf("%s %s not what gw %s writes: run 'gw agents' to update the instructions",
			strings.Join(stale, ", "), isAre(len(stale)), Version))
	}
	if !pausesOnWake(dir) {
		res.Notes = append(res.Notes, "the game does not handle GW_EVENT_RESUME: every game must show its own pause when the handheld "+
			"wakes up from sleep (see game_event in AGENTS.md); test it with 'sleep' in a script")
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
	unitAssets, p := assets.get(m.Tier) // unit tests run on the default device of the game, in the game's own profile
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
		what := first.Command + ": " + first.Message
		if tc.Kind == "online" { // no script, so no command either
			where, what = fmt.Sprintf("%s at frame %d", tc.Name, first.Frame), first.Message
			fix = "fix the game: the rules for online play are in guide/online.md"
		}
		out.fail(exitFailed, problem{Code: "test.failed", Message: where + ": " + what, Fix: fix})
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
	if m.Netplay != nil && other == nil {
		for i := range m.Netplay.Modes {
			jobs = append(jobs, testJob{name: "online/" + m.Netplay.Modes[i].ID, mode: &m.Netplay.Modes[i]})
		}
	}
	if *only != "" {
		all := len(jobs)
		if jobs, p = selectTests(jobs, *only); p != nil {
			out.fail(exitUsage, *p)
			return finish()
		}
		res.Notes = append(res.Notes, fmt.Sprintf("ran only %d of %d tests (--only)", len(jobs), all))
	}
	if slices.ContainsFunc(jobs, func(j testJob) bool { return j.script != "" || j.mode != nil }) {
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
			if j.mode != nil {
				jobs[i].run = func() *testCase { return runOnlineTest(repeat, m, assets, j.mode) }
			}
			if j.script != "" {
				jobs[i].run = func() *testCase { return runTestFile(dir, j.script, bin, repeat, m, assets, *update, *record, other) }
			}
		}
	}
	for _, tc := range runTests(jobs, stderr) {
		add(tc)
	}
	if n := canvasNote(res.Tests); n != "" {
		res.Notes = append(res.Notes, n)
	}
	return finish()
}

// canvasNote tells when a game keeps drawing on a large canvas that is already on the screen. It works, but a handheld with a phone's
// GPU then has to load and store the whole screen each time and drops frames. Once in a frame costs little.
func canvasNote(tests []*testCase) string {
	var worst *testCase
	for _, tc := range tests {
		if tc.CanvasAgain != nil && tc.CanvasAgain.Times > 1 && (worst == nil || tc.CanvasAgain.Times > worst.CanvasAgain.Times) {
			worst = tc
		}
	}
	if worst == nil {
		return ""
	}
	c := worst.CanvasAgain
	return fmt.Sprintf("slow on Android handhelds: frame %d of %s on %s changes a large canvas after it was drawn to the screen, %d times in "+
		"that frame: finish each canvas first and then draw it to the screen once, or use a canvas smaller than a tenth of the picture "+
		"(see Off-screen canvas in AGENTS.md)", c.Frame, worst.File, c.On, c.Times)
}

// testJob is one test: one in the unit test program, one test script (script is its file), or the match that gw
// test plays by itself in an online mode (mode).
type testJob struct {
	name, script string
	mode         *netMode
	run          func() *testCase
}

// selectTests picks the tests listed in --only. Every name must match a test; a wrong one gives an error that
// lists the tests there are.
func selectTests(jobs []testJob, only string) ([]testJob, *problem) {
	picked := make([]bool, len(jobs))
	for _, want := range strings.Split(only, ",") {
		found := false
		like := regexp.MustCompile("^" + strings.ReplaceAll(regexp.QuoteMeta(strings.TrimSpace(want)), `\*`, ".*") + "$") // * also matches the / in the names of unit tests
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

// cores limits the number of game processes that run at once to the number of processor cores. Each unit test
// and each run of a script is one process.
var cores = make(chan struct{}, runtime.NumCPU())

// takeCore waits for a free core. The function it returns gives the core back and adds the time used to tc.
func takeCore(tc *testCase) func() {
	cores <- struct{}{}
	start := time.Now()
	return func() {
		tc.took += time.Since(start)
		<-cores
	}
}

// runTests runs all tests at the same time (see cores for the number of processes) and returns the results in
// the order of jobs. It writes a line to say whenever a test is finished (with the time of all its runs added
// together), so that progress is visible when the tests take several minutes.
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

// unitTestJobs lists all tests in the unit test program. Each one runs in a process of its own (see
// simulator/unit.c for the protocol).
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

// relPath converts the path of a source file given by the compiler to a path relative to the project directory.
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
	// Unit tests run on the default device of the game (a modern game needs a device to give the picture
	// width).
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
			printEffects(w, tc)
			printDevices(w, tc)
			printValues(w, tc)
			continue
		}
		fmt.Fprintf(w, "FAIL %s\n", tc.Name)
		printEffects(w, tc)
		if tc.Kind == "script" && tc.Peak != nil && tc.Peak.DrawBudget != 0 {
			fmt.Fprintf(w, "     %s\n", strings.TrimPrefix(peakText(tc), ", "))
		}
		printValues(w, tc)
		for _, f := range tc.Failures {
			if tc.Kind == "online" {
				fmt.Fprintf(w, "     at frame %d: %s\n", f.Frame, f.Message)
				continue
			}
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

// runTestFile runs a test script. After a failed expect or snapshot it continues; it stops when the game
// reports an error, crashes or exits early. bin does the complete run, and repeat (hostRepeat) does the other
// checks.
func runTestFile(dir, file, bin, repeat string, m *manifest, assets *assetCache, update bool, record string, other *platform) *testCase {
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
	if other != nil {
		logs, err := os.MkdirTemp("", "gw-device-")
		if err != nil {
			tc.Failures = append(tc.Failures, testFailure{Message: err.Error()})
			return tc
		}
		defer os.RemoveAll(logs)
		plat.DrawLog = filepath.Join(logs, "own")
	}
	states, ok, queried := run.play(plat, nil)
	ok = checkDrawBudget(tc, tc.Peak, plat.ID) && ok
	tc.Passed = ok
	if !ok {
		return tc
	}
	if other != nil {
		if miss := script.pressed() &^ other.buttonMask(); miss != 0 {
			tc.Values = append(tc.Values, "not run on "+other.ID+", which does not have all the buttons that the script presses")
			return tc
		}
		tc.Passed = run.onDevice(plat, other, states)
		return tc
	}
	// The runs below only check and do not affect each other, so list them and run them at the same time.
	// Reason: a script runs about ten times or more, and one after another the longest script would decide how
	// long the tests take.
	var runs []crossRun
	// Match: run once with each other human seat as the local one. The state hashes from the game must be the
	// same (the logic must not read gw_match.me).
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
	// Screen modes: run once in each other mode that the game can use on this device. The exported state must
	// be the same and the draw cost must stay within the budget (pictures are not compared).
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
	// Native ratios: run native once for each ratio that the game has and this device did not use, on a screen
	// exactly as large as that canvas. The exported state must be the same and the draw cost must stay within
	// the budget (pictures are not compared).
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
	// Modern profile: the picture width may only affect what is drawn. Run once at each of the other widths;
	// the exported state must be the same (pictures are not compared).
	if plat.runTier(m) == "modern" {
		for _, w := range modernWidths {
			if w == plat.ModernWidth {
				continue
			}
			other := *plat
			other.ID, other.ModernWidth, other.ScreenMode = fmt.Sprintf("%s at width %d", plat.ID, w), w, ""
			if !other.runs(m) {
				continue // an HD-only game does not run where HD does not fit
			}
			check := &crossCheck{on: fmt.Sprintf("width %d", plat.ModernWidth), states: states,
				why: "the picture width (gw_width()) may change what is drawn, never the game state: keep the playfield and the rules the same on every width"}
			runs = append(runs, crossRun{&other, check, ""})
		}
	}
	// A modern game compatible with G&W: run again on the G&W in the classic profile (320 wide, effect level
	// 1). The draw cost must stay within the budget of the G&W. The G&W version is a separate package without
	// online play, and its state may differ (for example, a playfield narrowed to fit the screen), so the
	// exported state is not compared (docs/sdk-and-abi.md). This run is skipped if the script presses buttons
	// that the G&W does not have (extra shortcuts such as X, Y, L1 and R1): the same input cannot occur on the
	// G&W.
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
	// The game asked for the system language, which may only decide what text is drawn. Run again in each
	// language declared in game.json (one language for the whole script; the language command has no effect).
	// The exported state must be the same.
	if run.langQueried {
		on := plat.ID + " in en"
		if script.usesLanguage() {
			on = plat.ID + " with the script's language commands"
		}
		for _, l := range m.languages() {
			if l == 0 && !script.usesLanguage() {
				continue // the complete run was already in English
			}
			check := &crossCheck{on: on, states: states, fixLang: true, lang: l,
				why: "the system language (gw_language()) may change which strings are drawn, never the game state: keep the rules and the layout of the playfield the same in every language"}
			o := *plat
			o.ID = fmt.Sprintf("%s in %s", plat.ID, languageCodes[l])
			runs = append(runs, crossRun{&o, check, ""})
		}
	}
	// The game asked what the device can do. The answers may only affect presentation: run again on the other
	// platforms, where the exported state must be the same.
	for _, id := range platformIDs() {
		if !queried || id == plat.ID || (gnwChecked && id == defaultPlatform) {
			continue
		}
		other, err := loadPlatform(id)
		if err != nil || !other.runs(m) || script.pressed()&^other.buttonMask() != 0 {
			continue // that device cannot run this game or does not have the buttons that the script presses
		}
		check := &crossCheck{on: plat.ID, states: states, ownPackage: other.Profile != plat.Profile,
			why: "what gw_effects() and gw_info() return may change what is drawn or played, never the game state"}
		runs = append(runs, crossRun{other, check, ""})
	}
	var logs []string
	if m.Effects != nil && plat.runTier(m) == "modern" {
		more, files, cleanup, err := run.effectRuns(plat, states)
		if err != nil {
			tc.Failures = append(tc.Failures, testFailure{Command: "effects", Message: err.Error()})
			tc.Passed = false
			return tc
		}
		defer cleanup()
		runs, logs = append(runs, more...), files
	}
	tc.Passed = run.cross(runs) && (logs == nil || run.checkEffects(plat, logs))
	return tc
}

// crossRun is one check after the complete run of a script. If budget is not empty, the draw cost must also
// stay within the budget of that device; budget is the name of the device in the report.
type crossRun struct {
	plat   *platform
	check  *crossCheck
	budget string
}

// cross does several checks at the same time and then looks at the results in the order of the list. The report
// has only the first one that failed.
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

// assetMemoryLine matches the log lines of the runtime when it cannot cache an asset (firmware/runtime/api.c;
// the Host Runtime changes "game: " to "[frame N] ").
var assetMemoryLine = regexp.MustCompile(`^(?:game: |\[frame \d+\] )((?:no heap left to cache asset|no memory left to cache density \d+ of smooth font|no memory left to cache the HD glyphs of smooth font|cannot load the HD image) .*)$`)

// checkDrawBudget checks that the frame with the highest draw cost in a run did not exceed the budget, and
// records a failure if it did (on is the device).
func checkDrawBudget(tc *testCase, p *testPeak, on string) bool {
	if p.redrawn > 0 && (tc.CanvasAgain == nil || p.redrawn > tc.CanvasAgain.Times) {
		tc.CanvasAgain = &canvasAgain{p.redrawn, p.redrawnFrame, on}
	}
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

// assetCache compiles the assets once for each profile: a game compatible with G&W uses the classic assets on
// the G&W.
type assetCache struct {
	dir   string
	mu    sync.Mutex // several tests run at once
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

// scriptRun is one or more runs of a test script: first a complete run on the script's own platform, then runs
// that check the exported state on other platforms.
type scriptRun struct {
	dir, bin, repeat string
	assets           *assetCache
	m                *manifest
	update           bool
	record           string // if not empty, record the input of the script to record/<script>.gwr
	tc               *testCase
	script           *testScript
	// The game asked for the system language in the complete run, so check the other languages declared in
	// game.json too.
	langQueried bool
	// From the complete run: the chain of state hashes of the match (gw_match_check) at every expect and at the
	// end of the script, and whether the game passed in any state.
	chains  []string
	checked bool
}

// crossCheck is all state exported at every expect and at the end when the script ran on its own platform (on).
type crossCheck struct {
	on     string
	states []map[string][]byte
	why    string    // explains the rule if the state differs
	peak   *testPeak // if not nil, records the highest resource use of this run (to check the budget of this device)
	// With fixLang the whole script runs in the system language lang (GW_LANG_*), and the language command of
	// the script has no effect.
	fixLang bool
	lang    int
	// If me is not 0, this run takes that seat as the local one (in a match) and compares only the hash chain
	// chains, not the exported state.
	me     int
	chains []string
	// ownPackage: this device and the script's platform use different packages (their CPU profiles differ: G&W
	// and Linux handhelds), so the state may differ and the script only has to run to its end.
	ownPackage bool
}

// modernWidths are the four picture widths at which gw test runs modern games: for screens of 1:1, 4:3, 3:2 and
// 16:9.
var modernWidths = []int{240, 320, 360, 427}

// stateText formats one exported value for people to read.
func stateText(raw []byte, found bool) string {
	if !found {
		return "(not exported)"
	}
	if v, err := intValue(raw); err == nil {
		return fmt.Sprint(v)
	}
	return fmt.Sprintf("(%d bytes) %x", len(raw), raw)
}

// stateDiff finds the first item that differs between two sets of exported state (sorted by name).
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

// play runs the script on plat. If check is nil, this is a complete run: it checks expect and snapshot and
// returns the state at every expect and at the end. Otherwise it only checks that the state exported at these
// moments is the same as in check (it does not compare pictures and does not write print and watch output).
// queried means that the game asked for something that depends on the device. The Host Runtime reports this
// when it exports the state, so it is known only where the script reads the state (expect, print, watch, match,
// restart) and at the end of the script.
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
	language := 0 // system language set by the language command of the test script, kept across restarts
	if shadow && check.fixLang {
		language = check.lang
	}
	noteLang := func() {
		if !shadow && h != nil && h.langQueried {
			r.langQueried = true
		}
	}
	var matchArgs []string // during a match: --match of the Host Runtime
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
	// Recording (--record): the buttons of each frame and the system events. A script with a restart, reopen or
	// powercut cannot be recorded as one file. A script that begins with match is recorded as a match (recMatch
	// holds the bytes of gw_match, and recFrames has the seats of every frame); one that starts a match later
	// cannot be recorded.
	var recFrames []uint16
	var recMatch []byte
	var recEvents []replayEvent
	recOK := true
	var watching []string
	// show writes exported values to the report, all of them if keys is empty.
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
	// collect records the highest use of each resource in this Host Runtime process (called before it is
	// restarted and at the end).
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
		p.HD, p.HDSize = max(p.HD, st.HD), max(p.HDSize, st.HDSize)
		p.HDReads = max(p.HDReads, st.HDReads)
		if st.Redrawn > p.redrawn {
			p.redrawn, p.redrawnFrame = st.Redrawn, st.RedrawnFrame
		}
		p.effectsOn, p.pixels = st.EffectsOn, st.Pixels
	}
	restart := func() error {
		queried = queried || h.queried
		noteLang()
		err := start()
		frames, exited = 0, false
		restarts++
		return err
	}
	// sheet: the name of the sheet, how many frames apart the pictures are, the frame it starts from, and the
	// pictures captured so far.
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
	// step runs a number of frames. If the power is cut during a save, it restarts automatically. It returns
	// false on an error, after recording the failure. With watch it runs frame by frame and records the
	// exported values after each one.
	var step func(c testCmd, n int, buttons uint32) bool
	// Match: the number of seats, and which of them have left (they get 0x8000 in every frame after that).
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
	ok, checksOK := true, true // ok: the script can go on; checksOK: every expect and snapshot passed
	// same checks that the state exported at this moment is the same as on the script's own platform (a
	// complete run only records it).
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
	// chain records the chain of state hashes of the match at every expect and at the end of the script. The
	// runs with another seat as the local one compare each of them.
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
	// If the script checks sounds, clear the earlier list before every press, hold and wait: expect sound looks
	// at what was played during the last of these commands.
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
			_, _ = h.state() // only to find out whether the game asked what the device can do in this process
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
				powercutLine = 0 // the game saved on exit and the power was cut halfway: open it again all the same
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
		case "menu", "sleep":
			ev := gwEventMenuClosed
			if c.op == "sleep" {
				ev = gwEventResume
			}
			recEvents = append(recEvents, replayEvent{uint32(len(recFrames)), uint32(ev)})
			if err := h.event(ev); err != nil {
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
	// An asset did not fit in the cache (the heap or HD memory is full): on the device that image, text or
	// sound effect would be missing, so this is a failure.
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

// intValue converts an exported little-endian integer of 1, 2, 4 or 8 bytes to int64.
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

// snapshot compares the current picture with the reference image. With update it writes the reference image
// instead.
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

// peakText is the phrase about resource use in the test report: the frame that used the largest part of the
// draw budget on any screen, and the highest use of the heap (and of HD memory, if the game used any).
func peakText(tc *testCase) string {
	p, d := tc.Peak, tc.DrawHighest
	if p == nil || d == nil {
		return ""
	}
	s := fmt.Sprintf(", draw peak %d%% of budget at frame %d on %s, heap peak %d of %d bytes", d.Percent, d.Frame, d.On, p.Heap, p.HeapSize)
	if p.HD > 0 {
		s += fmt.Sprintf(", HD memory peak %.1f of %d MB", float64(p.HD)/(1<<20), p.HDSize>>20)
	}
	return s
}
