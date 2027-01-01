package main

import (
	"bufio"
	"bytes"
	"cmp"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"

	"github.com/abxys-games/abxys-sdk/internal/fb"
	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

// Compiler flags for the game and the Host Runtime. The flags that make results deterministic are the same as
// for the device (see docs/sdk-and-abi.md). On the desktop ASan and UBSan are on, so out-of-bounds access and
// undefined behavior are reported at once.
var hostCFlags = []string{"-std=c11", "-g", "-O1", "-Wall", "-Wextra",
	"-funsigned-char", "-ffp-contract=off", "-fno-math-errno", "-DHAL_DRAW_PARTS=1",
	"-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-omit-frame-pointer"}

// hostCC is the compiler for the Host Runtime: the one given by CC, then the one from gw setup (installed
// only if the one of the system does not work), then cc of the system.
func hostCC() string {
	if cc := os.Getenv("CC"); cc != "" {
		return cc
	}
	if d := toolchain.Desktop(); d != "" {
		if cc := filepath.Join(d, "bin", "cc"); toolchain.IsExecutable(cc) {
			return cc
		}
	}
	return "cc"
}

// gameSources lists all C files under src/ in the project, including subdirectories.
func gameSources(dir string) ([]string, error) {
	var srcs []string
	err := filepath.WalkDir(filepath.Join(dir, "src"), func(p string, d os.DirEntry, err error) error {
		if err == nil && !d.IsDir() && strings.HasSuffix(p, ".c") {
			srcs = append(srcs, p)
		}
		return err
	})
	sort.Strings(srcs)
	if err == nil && len(srcs) == 0 {
		err = fmt.Errorf("no .c files in %s", filepath.Join(dir, "src"))
	}
	return srcs, err
}

// buildHost compiles the game, the SDK and the Host Runtime into one native program and returns its path. If
// window is true, it has an SDL3 window.
func buildHost(dir string, window bool) (string, *problem) {
	if window {
		return compileHost(dir, hostWindow, nil)
	}
	return compileHost(dir, hostHeadless, nil)
}

// unitTestSources lists the unit tests of the project, tests/*_test.c.
func unitTestSources(dir string) []string {
	m, _ := filepath.Glob(filepath.Join(dir, "tests", "*_test.c"))
	sort.Strings(m)
	return m
}

// buildUnit compiles the game, the unit tests, the SDK and the Host Runtime into the unit test program (its
// main is in simulator/unit.c).
func buildUnit(dir string, tests []string) (string, *problem) {
	return compileHost(dir, hostUnit, tests)
}

// hostProgram is one kind of native program built from the game, the SDK and the portable runtime.
type hostProgram struct {
	out   string // file name under build/host/
	entry string // the source file with main, under simulator/
	args  []string
	// more returns additional source files (full paths in the SDK directory) and compiler flags.
	more func(sdk string) (srcs, args []string, err error)
	// libs returns additional compiler flags and the libraries to link.
	libs func() (cflags, ldflags []string, p *problem)
	fast bool // compile the renderer with rendererCFlags
}

// rendererCFlags are added after the other flags for sdk/src/core (the renderer etc.) when fast is set:
// optimize, and leave out the bounds checks.
var rendererCFlags = []string{"-O2", "-fno-sanitize=all"}

var (
	hostHeadless = hostProgram{out: "game", entry: "host.c"}
	hostWindow   = hostProgram{out: "game-window", entry: "host.c", args: []string{"-DGW_HOST_SDL"}, more: simulatorSource("sdl.c"), libs: sdlFlags}
	// hostRepeat is used when gw test runs a script again on other screens, in other languages and for other
	// seats. Reason: nearly all the time goes into drawing pixels, and this is two to three times as fast.
	// Every script first runs completely with hostHeadless, which has all checks, and that run catches
	// out-of-bounds data that the game gives to the renderer (maps, text). The code of the game and the system
	// interface are still checked in the repeated runs.
	hostRepeat = hostProgram{out: "game-repeat", entry: "host.c", fast: true}
	hostUnit   = hostProgram{out: "unit", entry: "host.c", args: []string{"-DGW_HOST_UNIT"}, more: simulatorSource("unit.c")}
)

func simulatorSource(name string) func(sdk string) ([]string, []string, error) {
	return func(sdk string) ([]string, []string, error) {
		return []string{filepath.Join(sdk, "simulator", name)}, nil, nil
	}
}

// compileHost compiles a native program and returns its path. extra are additional source files compiled with
// the game (unit tests).
func compileHost(dir string, prog hostProgram, extra []string) (string, *problem) {
	sdk, err := sdkRoot()
	if err != nil {
		return "", &problem{Code: "internal.sdk", Message: "cannot unpack SDK: " + err.Error()}
	}
	// The source files of the game are compiled every time. The source files of the SDK and the runtime
	// (sdkSrcs) are compiled once and their object files are cached.
	srcs, err := gameSources(dir)
	if err != nil {
		return "", &problem{Code: "build.no_sources", Message: err.Error(), Fix: "put the game's C files under src/"}
	}
	var sdkSrcs []string
	for _, sub := range []string{"sdk/src/game", "sdk/src/core"} {
		m, _ := filepath.Glob(filepath.Join(sdk, sub, "*.c"))
		sdkSrcs = append(sdkSrcs, m...)
	}
	// The portable runtime: the implementation of gw_api and the system services it uses, from the same source
	// as the firmware. simulator/port.c is its port to the desktop.
	runtime := []string{"runtime/api.c", "runtime/draw.c", "runtime/records.c", "runtime/stream.c", "runtime/pack.c", "services/audio.c", "services/log.c",
		"services/save.c", "services/screen.c", "services/settings.c"}
	for _, f := range runtime {
		sdkSrcs = append(sdkSrcs, filepath.Join(sdk, "firmware", filepath.FromSlash(f)))
	}
	sdkSrcs = append(sdkSrcs, filepath.Join(sdk, "simulator", "port.c"), filepath.Join(sdk, "simulator", prog.entry))
	srcs = append(srcs, extra...)
	outDir := filepath.Join(dir, "build", "host")
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return "", &problem{Code: "build.output", Message: err.Error()}
	}
	out := filepath.Join(outDir, prog.out)
	args := append([]string{}, hostCFlags...)
	args = append(args, "-I", filepath.Join(sdk, "sdk", "include"), "-I", filepath.Join(sdk, "sdk", "src", "core"),
		"-I", filepath.Join(sdk, "firmware"), "-I", filepath.Join(sdk, "simulator"))
	args = append(args, prog.args...)
	if prog.more != nil {
		msrcs, margs, err := prog.more(sdk)
		if err != nil {
			return "", &problem{Code: "internal.sdk", Message: err.Error()}
		}
		sdkSrcs, args = append(sdkSrcs, msrcs...), append(args, margs...)
	}
	var libs []string
	if prog.libs != nil {
		cflags, ldflags, p := prog.libs()
		if p != nil {
			return "", p
		}
		args, libs = append(args, cflags...), ldflags
	}
	var core []string
	if prog.fast {
		inCore := func(f string) bool { return filepath.Dir(f) == filepath.Join(sdk, "sdk", "src", "core") }
		for _, f := range sdkSrcs {
			if inCore(f) {
				core = append(core, f)
			}
		}
		sdkSrcs = slices.DeleteFunc(sdkSrcs, inCore)
	}
	objs, msg, err := sdkObjects(sdk, sdkSrcs, args)
	if err == nil && prog.fast {
		var o []string
		o, msg, err = sdkObjects(sdk, core, append(append([]string{}, args...), rendererCFlags...))
		objs = append(objs, o...)
	}
	if err != nil {
		return "", &problem{Code: "build.compile_failed", Message: "compiling the SDK for the desktop failed:\n" + strings.TrimSpace(msg),
			Fix: "check the C compiler (gw doctor); CC selects another one"}
	}
	gen, p := prepareAssets(dir, assetScanSources(dir, extra))
	if p != nil {
		return "", p
	}
	args = append(args, "-I", filepath.Join(dir, "src"), "-I", gen)
	args = append(args, srcs...)
	args = append(args, objs...)
	args = append(args, libs...)
	args = append(args, "-lm", "-o", out)
	cmd := exec.Command(hostCC(), args...)
	if msg, err := cmd.CombinedOutput(); err != nil {
		fix := "fix the errors above in src/"
		if len(extra) > 0 {
			fix = "fix the errors above in src/ or tests/*_test.c (functions a test calls must not be static; declare them in a header under src/)"
		}
		return "", &problem{Code: "build.compile_failed", Message: "compiling for the desktop failed:\n" + strings.TrimSpace(string(msg)),
			Fix: fix}
	}
	return out, nil
}

var ccVersion = sync.OnceValue(func() string {
	out, _ := exec.Command(hostCC(), "--version").Output()
	return string(out)
})

// sdkObjects compiles each source file of the SDK and the runtime to an object file in obj/<key>/ under the
// unpacked SDK directory, to be reused later. The SDK directory is addressed by content (sdkRoot), so the
// source files never change. The key is the compiler with its version plus all compiler flags, so each
// compiler, set of flags and entry point (unit tests, window, launcher) has its own set. Files that are not
// cached are compiled in parallel. Each is written to a temporary file and then renamed, so several gw
// processes at once never read half a file.
func sdkObjects(sdk string, srcs, args []string) (objs []string, msg string, err error) {
	h := sha256.Sum256([]byte(hostCC() + "\x00" + ccVersion() + "\x00" + strings.Join(args, "\x00")))
	dir := filepath.Join(sdk, "obj", hex.EncodeToString(h[:])[:16])
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return nil, err.Error(), err
	}
	var mu sync.Mutex
	var wg sync.WaitGroup
	limit := make(chan struct{}, runtime.NumCPU())
	for _, src := range srcs {
		rel, _ := filepath.Rel(sdk, src)
		obj := filepath.Join(dir, strings.ReplaceAll(filepath.ToSlash(rel), "/", "_")+".o")
		objs = append(objs, obj)
		if _, e := os.Stat(obj); e == nil {
			continue
		}
		wg.Add(1)
		go func(src, obj string) {
			defer wg.Done()
			limit <- struct{}{}
			defer func() { <-limit }()
			tmp := fmt.Sprintf("%s.%d.tmp", obj, os.Getpid())
			cc := append(append([]string{}, args...), "-c", src, "-o", tmp)
			out, e := exec.Command(hostCC(), cc...).CombinedOutput()
			if e == nil {
				e = os.Rename(tmp, obj)
			}
			if e != nil {
				os.Remove(tmp)
				mu.Lock()
				msg, err = msg+string(out), e
				mu.Unlock()
			}
		}(src, obj)
	}
	wg.Wait()
	return objs, msg, err
}

func sdlFlags() (cflags, libs []string, p *problem) {
	if d := toolchain.Desktop(); d != "" {
		lib := filepath.Join(d, "lib")
		return []string{"-I" + filepath.Join(d, "include")}, []string{"-L" + lib, "-lSDL3", "-Wl,-rpath," + lib}, nil
	}
	fix := "run 'gw setup'; or use 'gw run --headless'"
	pc, err := exec.LookPath("pkg-config")
	if err != nil {
		return nil, nil, &problem{Code: "build.no_sdl3", Message: "pkg-config not found, cannot locate SDL3", Fix: fix}
	}
	c, err1 := exec.Command(pc, "--cflags", "sdl3").Output()
	l, err2 := exec.Command(pc, "--libs", "sdl3").Output()
	if err1 != nil || err2 != nil {
		return nil, nil, &problem{Code: "build.no_sdl3", Message: "SDL3 not found by pkg-config", Fix: fix}
	}
	return strings.Fields(string(c)), strings.Fields(string(l)), nil
}

// hostEnv is the environment for running the Host Runtime: no check for memory leaks (a game need not free its
// memory on exit), and stop at once on an error.
func hostEnv() []string {
	return append(os.Environ(), "ASAN_OPTIONS=detect_leaks=0:abort_on_error=0",
		"UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
}

// testDay is the date of the daily run in gw test (gw_record_today()): 2026-01-01, so that results do not
// depend on the day of the test.
const testDay = 20454

// hostArgs are the common arguments of the Host Runtime. tier is the profile of this run (platform.runTier),
// and assets must be the assets for that profile.
func hostArgs(m *manifest, tier, assets, saveDir string, seed uint32) []string {
	args := []string{"--seed", strconv.FormatUint(uint64(seed), 10), "--heap", strconv.FormatUint(uint64(m.heapFor(tier)), 10),
		"--fps", strconv.Itoa(m.FPS), "--tier", strconv.Itoa(int(tierCode(tier))), "--save-dir", saveDir}
	if assets != "" {
		args = append(args, "--assets", assets)
	}
	if path, err := recordsFile(m); err != nil {
		fmt.Fprintf(os.Stderr, "gw: cannot write the records file: %v\n", err)
	} else if path != "" {
		args = append(args, "--records", path)
	}
	return args
}

// logBuffer collects the standard error of the Host Runtime (game log and crash reports) and can also forward
// it to the user.
type logBuffer struct {
	mu      sync.Mutex
	buf     bytes.Buffer
	forward io.Writer
}

func (l *logBuffer) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.forward != nil {
		l.forward.Write(p)
	}
	return l.buf.Write(p)
}

// lines returns the last n lines.
func (l *logBuffer) lines(n int) []string {
	l.mu.Lock()
	defer l.mu.Unlock()
	all := strings.Split(strings.TrimRight(l.buf.String(), "\n"), "\n")
	if len(all) == 1 && all[0] == "" {
		return []string{}
	}
	if len(all) > n {
		all = all[len(all)-n:]
	}
	return all
}

// hostProc is a Host Runtime process that runs headless and is controlled with the protocol in
// simulator/host.c.
type hostProc struct {
	cmd    *exec.Cmd
	in     io.WriteCloser
	out    *bufio.Reader
	log    *logBuffer
	tmpDir string
	screen [2]int // pixels of a screenshot (the screen of the device), 320×240 by default
	// The game asked for something that depends on the device (the set of buttons, gw_info). The Host Runtime
	// reports it in its answer to state.
	queried bool
	// The game asked for the system language (GW_INFO_LANGUAGE), also reported in the answer to state.
	langQueried bool
	// Exports dropped because there was no room: how many, and the first key (reported by the Host Runtime in
	// its answer to state).
	dropped    int
	droppedKey string
}

func startHost(bin string, args []string, log *logBuffer) (*hostProc, error) {
	tmp, err := os.MkdirTemp("", "gw-host-")
	if err != nil {
		return nil, err
	}
	cmd := exec.Command(bin, args...)
	cmd.Env = hostEnv()
	cmd.Stderr = log
	in, err := cmd.StdinPipe()
	if err != nil {
		return nil, err
	}
	out, err := cmd.StdoutPipe()
	if err != nil {
		return nil, err
	}
	if err := cmd.Start(); err != nil {
		return nil, err
	}
	return &hostProc{cmd: cmd, in: in, out: bufio.NewReader(out), log: log, tmpDir: tmp, screen: [2]int{320, 240}}, nil
}

// request sends a command and returns the lines before "ok" and the "ok" line itself.
func (h *hostProc) request(line string) (body []string, okLine string, err error) {
	if _, err := fmt.Fprintln(h.in, line); err != nil {
		return nil, "", h.died()
	}
	for {
		s, err := h.out.ReadString('\n')
		if err != nil {
			return nil, "", h.died()
		}
		s = strings.TrimRight(s, "\n")
		switch {
		case s == "ok" || strings.HasPrefix(s, "ok "):
			return body, s, nil
		case strings.HasPrefix(s, "err "):
			return nil, "", fmt.Errorf("host runtime: %s", s[4:])
		default:
			body = append(body, s)
		}
	}
}

// errPowerCut means that the Host Runtime "lost power" halfway through a save, as the powercut command asked,
// and exited.
var errPowerCut = errors.New("power cut while saving")

// died waits for the process to end after it exited unexpectedly (including powercut) and returns an error with
// its exit status. The crash report is in the log.
func (h *hostProc) died() error {
	defer os.RemoveAll(h.tmpDir)
	err := h.cmd.Wait()
	var ee *exec.ExitError
	if errors.As(err, &ee) && ee.ExitCode() == 75 {
		return errPowerCut
	}
	if err == nil {
		return fmt.Errorf("the game exited unexpectedly")
	}
	return fmt.Errorf("the game crashed (%v)", err)
}

// kill simulates a power cut: the process ends at once, without an exit event. Kill the process before closing
// the pipe: the other way round, the Host Runtime might see the end of its input first and send the game the
// exit events of a normal shutdown.
func (h *hostProc) kill() {
	defer os.RemoveAll(h.tmpDir)
	_ = h.cmd.Process.Kill()
	h.in.Close()
	_ = h.cmd.Wait()
}

// event sends an event to the game (GW_EVENT_MENU_CLOSED etc.).
func (h *hostProc) event(ev int) error {
	_, _, err := h.request(fmt.Sprintf("event %d", ev))
	return err
}

// language changes the system language (GW_LANG_*).
func (h *hostProc) language(l int) error {
	_, _, err := h.request("language " + languageCodes[l])
	return err
}

// powercut cuts the power when the next save has written percent%.
func (h *hostProc) powercut(percent int) error {
	_, _, err := h.request(fmt.Sprintf("powercut %d", percent))
	return err
}

// step runs n frames with buttons held down. It returns the total number of frames run so far and whether the
// game asked to exit.
func (h *hostProc) step(n int, buttons uint32) (frames int, exited bool, err error) {
	_, ok, err := h.request(fmt.Sprintf("step %d %x", n, buttons))
	if err != nil {
		return 0, false, err
	}
	f := strings.Fields(ok)
	if len(f) < 2 {
		return 0, false, fmt.Errorf("host runtime: bad reply %q", ok)
	}
	frames, err = strconv.Atoi(f[1])
	return frames, len(f) > 2 && f[2] == "exit", err
}

// seats is step for a match: it gives the buttons of each seat (0x8000 means that the seat leaves).
func (h *hostProc) seats(n int, buttons []uint16) (frames int, exited bool, err error) {
	line := fmt.Sprintf("seats %d", n)
	for _, b := range buttons {
		line += fmt.Sprintf(" %x", b)
	}
	_, ok, err := h.request(line)
	if err != nil {
		return 0, false, err
	}
	f := strings.Fields(ok)
	if len(f) < 2 {
		return 0, false, fmt.Errorf("host runtime: bad reply %q", ok)
	}
	frames, err = strconv.Atoi(f[1])
	return frames, len(f) > 2 && f[2] == "exit", err
}

// draw turns RENDER on or off for the frames that seats runs from now on.
func (h *hostProc) draw(on bool) error {
	n := 0
	if on {
		n = 1
	}
	_, _, err := h.request(fmt.Sprintf("draw %d", n))
	return err
}

// matchState is the chain of state hashes of a match (gw_match_check) and the result reported by the game
// (gw_match_end).
type matchState struct {
	chain   string
	checks  int
	ended   bool
	places  string // place of each team, separated by commas
	cleared int
	score   int
}

func (h *hostProc) match() (matchState, error) {
	body, _, err := h.request("match")
	if err != nil {
		return matchState{}, err
	}
	var m matchState
	var ended int
	if len(body) != 1 {
		return m, fmt.Errorf("host runtime: bad reply to match")
	}
	if _, err := fmt.Sscanf(body[0], "match %s %d %d %s %d %d", &m.chain, &m.checks, &ended, &m.places, &m.cleared, &m.score); err != nil {
		return m, fmt.Errorf("host runtime: bad reply %q", body[0])
	}
	m.ended = ended != 0
	return m, nil
}

// record appends the picture and sound of every frame from the next one on to video.bgr0 and audio.s16le in
// dir. If dir is empty, it stops.
func (h *hostProc) record(dir string) error {
	if dir == "" {
		_, _, err := h.request("record off")
		return err
	}
	_, _, err := h.request("record " + dir)
	return err
}

// shot returns the current picture.
func (h *hostProc) shot() (*fb.Frame, error) {
	path := filepath.Join(h.tmpDir, "shot.bgr0")
	if _, _, err := h.request("shot " + path); err != nil {
		return nil, err
	}
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	return fb.FromRaw(raw, h.screen[0], h.screen[1])
}

// state returns all state that the game exported with export_state.
func (h *hostProc) state() (map[string][]byte, error) {
	body, _, err := h.request("state")
	if err != nil {
		return nil, err
	}
	out := map[string][]byte{}
	for _, line := range body {
		f := strings.Fields(line)
		if len(f) == 3 && f[0] == "state" {
			b := make([]byte, len(f[2])/2)
			for i := range b {
				v, _ := strconv.ParseUint(f[2][2*i:2*i+2], 16, 8)
				b[i] = byte(v)
			}
			out[f[1]] = b
		} else if len(f) == 2 && f[0] == "state" {
			out[f[1]] = []byte{}
		} else if line == "queried" {
			h.queried = true
		} else if line == "queried language" {
			h.langQueried = true
		} else if len(f) == 3 && f[0] == "dropped" {
			n, _ := strconv.Atoi(f[1])
			h.dropped, h.droppedKey = n, f[2]
		}
	}
	return out, nil
}

// hostStats is the highest use of each resource since the game started (the stats command of the Host Runtime).
type hostStats struct {
	Draw, DrawFrame, DrawBudget uint32
	Heap, HeapSize              uint32
	HD, HDSize, HDReads         uint32     // HD memory (0 when not used) and how often an HD image was read
	Redrawn, RedrawnFrame       uint32     // how often in one frame a large canvas that was already on the screen was drawn on again
	EffectsOn, Pixels           uint32     // the declared effects that are on, and how many pixels one layer has
	Parts                       []drawPart // the most expensive items of the frame with the highest draw cost, most expensive first
}

// drawPart is the draw cost of one way of drawing in a frame (all drawing of the same asset is counted
// together).
type drawPart struct {
	What    string `json:"what"`            // the way of drawing, for example "text with an outline"
	Asset   string `json:"asset,omitempty"` // asset name
	Blended bool   `json:"blended,omitempty"`
	Calls   uint32 `json:"calls"`
	Units   uint32 `json:"units"`
}

func (p drawPart) String() string {
	s := p.What
	if p.Asset != "" {
		s += " " + p.Asset
	}
	if p.Blended {
		s = "blended " + s
	}
	calls := "1 call"
	if p.Calls != 1 {
		calls = fmt.Sprintf("%d calls", p.Calls)
	}
	return fmt.Sprintf("%s (%s, %d units)", s, calls, p.Units)
}

// maxDrawParts is how many items a report lists: the ones after that are cheap and would only distract.
const maxDrawParts = 5

func (h *hostProc) stats() (hostStats, error) {
	body, _, err := h.request("stats")
	if err != nil {
		return hostStats{}, err
	}
	var s hostStats
	found := false
	for _, line := range body {
		if n, _ := fmt.Sscanf(line, "stats %d %d %d %d %d", &s.Draw, &s.DrawFrame, &s.DrawBudget, &s.Heap, &s.HeapSize); n == 5 {
			found = true
		} else if n, _ := fmt.Sscanf(line, "hd %d %d %d", &s.HD, &s.HDSize, &s.HDReads); n == 3 {
			continue
		} else if n, _ := fmt.Sscanf(line, "redrawn %d %d", &s.Redrawn, &s.RedrawnFrame); n == 2 {
			continue
		} else if n, _ := fmt.Sscanf(line, "effects %x %d", &s.EffectsOn, &s.Pixels); n == 2 {
			continue
		} else if f := strings.Split(line, "\t"); len(f) == 6 && f[0] == "part" {
			cost, _ := strconv.ParseUint(f[1], 10, 32)
			calls, _ := strconv.ParseUint(f[2], 10, 32)
			s.Parts = append(s.Parts, drawPart{What: f[4], Asset: f[5], Blended: f[3] == "1", Calls: uint32(calls), Units: uint32(cost)})
		}
	}
	if found {
		slices.SortStableFunc(s.Parts, func(a, b drawPart) int { return cmp.Compare(b.Units, a.Units) })
		s.Parts = s.Parts[:min(len(s.Parts), maxDrawParts)]
		return s, nil
	}
	return s, fmt.Errorf("the Host Runtime did not report stats")
}

// sounds returns the asset names of the sounds that the game played since the last call (sound effects and
// music), and clears the list in the Host Runtime.
func (h *hostProc) sounds() ([]string, error) {
	body, _, err := h.request("sounds")
	if err != nil {
		return nil, err
	}
	var out []string
	for _, line := range body {
		if f := strings.Fields(line); len(f) == 3 && f[0] == "sound" {
			out = append(out, f[2])
		}
	}
	return out, nil
}

// close lets the game receive EXIT_REQUESTED and SHUTDOWN and then exits.
func (h *hostProc) close() error {
	defer os.RemoveAll(h.tmpDir)
	fmt.Fprintln(h.in, "quit")
	h.in.Close()
	err := h.cmd.Wait()
	var ee *exec.ExitError
	if errors.As(err, &ee) && ee.ExitCode() == 75 {
		return errPowerCut
	}
	if err != nil {
		return fmt.Errorf("the game failed while shutting down (%v)", err)
	}
	return nil
}
