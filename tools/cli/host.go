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

// 编译游戏和 Host Runtime 的参数。确定性参数与设备一致（见 docs/sdk-and-abi.md）；
// 桌面上打开 ASan/UBSan，越界和未定义行为当场报出来。
var hostCFlags = []string{"-std=c11", "-g", "-O1", "-Wall", "-Wextra",
	"-funsigned-char", "-ffp-contract=off", "-fno-math-errno", "-DHAL_DRAW_PARTS=1",
	"-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-fno-omit-frame-pointer"}

// hostCC 是编译桌面运行环境的编译器：CC 指定的、gw setup 装的（系统的不能用时才装），然后是系统的 cc。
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

// gameSources 列出项目 src/ 下的全部 C 源码（含子目录）。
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

// buildHost 把游戏、SDK 和 Host Runtime 编译成一个本机程序，返回它的路径。window 为真时带上 SDL3 窗口。
func buildHost(dir string, window bool) (string, *problem) {
	if window {
		return compileHost(dir, hostWindow, nil)
	}
	return compileHost(dir, hostHeadless, nil)
}

// unitTestSources 列出项目的单元测试 tests/*_test.c。
func unitTestSources(dir string) []string {
	m, _ := filepath.Glob(filepath.Join(dir, "tests", "*_test.c"))
	sort.Strings(m)
	return m
}

// buildUnit 把游戏、单元测试、SDK 和 Host Runtime 编译成单元测试程序（simulator/unit.c 是它的 main）。
func buildUnit(dir string, tests []string) (string, *problem) {
	return compileHost(dir, hostUnit, tests)
}

// hostProgram 是用游戏、SDK 和可移植运行时编出的一种本机程序。
type hostProgram struct {
	out   string // build/host/ 下的文件名
	entry string // simulator/ 下带 main 的源文件
	args  []string
	// more 是另外的源文件（SDK 目录下的完整路径）和编译参数。
	more func(sdk string) (srcs, args []string, err error)
	// libs 是另外的编译参数和链接的库。
	libs func() (cflags, ldflags []string, p *problem)
	fast bool // 渲染器用 rendererCFlags 编译
}

// rendererCFlags 是 fast 时加在 sdk/src/core（渲染器等）的参数后面的：优化，不插越界检查。
var rendererCFlags = []string{"-O2", "-fno-sanitize=all"}

var (
	hostHeadless = hostProgram{out: "game", entry: "host.c"}
	hostWindow   = hostProgram{out: "game-window", entry: "host.c", args: []string{"-DGW_HOST_SDL"}, more: simulatorSource("sdl.c"), libs: sdlFlags}
	// hostRepeat 给 gw test 在别的屏幕、语言、席位上的重跑用。原因：时间几乎全花在画像素上，这样快两三倍；每个脚本先用带全部检查的
	// hostHeadless 完整跑过一遍，游戏交给渲染器的数据（地图、文字）越界在那一遍里抓；游戏代码和系统接口在重跑里照样检查。
	hostRepeat = hostProgram{out: "game-repeat", entry: "host.c", fast: true}
	hostUnit   = hostProgram{out: "unit", entry: "host.c", args: []string{"-DGW_HOST_UNIT"}, more: simulatorSource("unit.c")}
)

func simulatorSource(name string) func(sdk string) ([]string, []string, error) {
	return func(sdk string) ([]string, []string, error) {
		return []string{filepath.Join(sdk, "simulator", name)}, nil, nil
	}
}

// compileHost 编译一个本机程序，返回它的路径。extra 是另外和游戏一起编译的源文件（单元测试）。
func compileHost(dir string, prog hostProgram, extra []string) (string, *problem) {
	sdk, err := sdkRoot()
	if err != nil {
		return "", &problem{Code: "internal.sdk", Message: "cannot unpack SDK: " + err.Error()}
	}
	// 游戏自己的源文件每次都编译；SDK 和运行时的源文件（sdkSrcs）编译一次后缓存目标文件。
	srcs, err := gameSources(dir)
	if err != nil {
		return "", &problem{Code: "build.no_sources", Message: err.Error(), Fix: "put the game's C files under src/"}
	}
	var sdkSrcs []string
	for _, sub := range []string{"sdk/src/game", "sdk/src/core"} {
		m, _ := filepath.Glob(filepath.Join(sdk, sub, "*.c"))
		sdkSrcs = append(sdkSrcs, m...)
	}
	// 可移植运行时：gw_api 的实现和它用到的系统服务，与固件是同一份源码；simulator/port.c 是它在桌面上的移植层。
	runtime := []string{"runtime/api.c", "runtime/records.c", "runtime/stream.c", "services/audio.c", "services/log.c",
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

// sdkObjects 把 SDK 和运行时的源文件各编译成一个目标文件，放在解包出的 SDK 目录下的 obj/<键>/ 里，以后直接用。
// SDK 目录按内容寻址（sdkRoot），源文件不会变；键是编译器及其版本加全部编译参数，所以换编译器、换参数、
// 换入口（单元测试、窗口、启动器）各用各的一组。没有缓存的并行编译；先写临时文件再改名，多个 gw 同时运行也不会读到半个文件。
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

// hostEnv 是运行 Host Runtime 时的环境：不查内存泄漏（游戏退出时不必释放），出错时立即停下。
func hostEnv() []string {
	return append(os.Environ(), "ASAN_OPTIONS=detect_leaks=0:abort_on_error=0",
		"UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1")
}

// testDay 是 gw test 里每日一局的日期（gw_record_today()）：2026-01-01，测试的结果不随哪天跑而变。
const testDay = 20454

// hostArgs 是 Host Runtime 的公共参数。tier 是这次按哪个档位运行（platform.runTier），assets 要是这个档位的素材。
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

// logBuffer 收集 Host Runtime 的标准错误（游戏日志和崩溃报告），可以同时转发给用户。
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

// lines 返回最后 n 行。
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

// hostProc 是一个无头运行的 Host Runtime 进程，按 simulator/host.c 里的协议交互。
type hostProc struct {
	cmd    *exec.Cmd
	in     io.WriteCloser
	out    *bufio.Reader
	log    *logBuffer
	tmpDir string
	screen [2]int // 截图的像素数（设备的屏幕），默认 320×240
	// 游戏查询过因设备而异的事（按键集合、gw_info）；Host Runtime 在回答 state 时报告。
	queried bool
	// 游戏问过系统语言（GW_INFO_LANGUAGE）；同样在回答 state 时报告。
	langQueried bool
	// 放不下而被丢掉的导出：次数和第一个键（Host Runtime 在回答 state 时报告）。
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

// request 发一条命令，返回 "ok" 之前的各行和 "ok" 那一行。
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

// errPowerCut 表示 Host Runtime 按 powercut 命令在存档写到一半时“断电”退出了。
var errPowerCut = errors.New("power cut while saving")

// died 在进程意外退出（包括 powercut）时等它结束，返回带退出状态的错误；崩溃报告在日志里。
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

// kill 模拟直接断电：不发退出事件，立即结束进程。先杀进程再关管道：
// 反过来的话，Host Runtime 可能先读到输入结束，按正常关机给游戏发退出事件。
func (h *hostProc) kill() {
	defer os.RemoveAll(h.tmpDir)
	_ = h.cmd.Process.Kill()
	h.in.Close()
	_ = h.cmd.Wait()
}

// event 向游戏发送一个事件（GW_EVENT_MENU_CLOSED 等）。
func (h *hostProc) event(ev int) error {
	_, _, err := h.request(fmt.Sprintf("event %d", ev))
	return err
}

// language 换系统的语言（GW_LANG_*）。
func (h *hostProc) language(l int) error {
	_, _, err := h.request("language " + languageCodes[l])
	return err
}

// powercut 让下一次存档写到 percent% 时断电。
func (h *hostProc) powercut(percent int) error {
	_, _, err := h.request(fmt.Sprintf("powercut %d", percent))
	return err
}

// step 按住 buttons 运行 n 帧，返回已运行的总帧数，以及游戏是否请求了退出。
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

// seats 是对局里的 step：按席位给按键（0x8000 是这个席位离开）。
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

// matchState 是对局的状态哈希链（gw_match_check）和游戏报的结果（gw_match_end）。
type matchState struct {
	chain   string
	checks  int
	ended   bool
	places  string // 各队的名次，逗号分开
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

// record 从下一帧起把每帧的画面和声音追加到 dir 下的 video.bgr0 和 audio.s16le；dir 为空时停止。
func (h *hostProc) record(dir string) error {
	if dir == "" {
		_, _, err := h.request("record off")
		return err
	}
	_, _, err := h.request("record " + dir)
	return err
}

// shot 取当前画面。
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

// state 取游戏用 export_state 导出的全部状态。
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

// hostStats 是游戏启动以来各项资源的最高值（Host Runtime 的 stats 命令）。
type hostStats struct {
	Draw, DrawFrame, DrawBudget uint32
	Heap, HeapSize              uint32
	Parts                       []drawPart // 绘制量最高的那一帧里最贵的几项，贵的在前
}

// drawPart 是一帧里一种画法（画同一个素材的算在一起）花的绘制量。
type drawPart struct {
	What    string `json:"what"`            // 画法，例如 "text with an outline"
	Asset   string `json:"asset,omitempty"` // 素材名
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

// maxDrawParts 是报告里列几项：再往后的都不贵，列出来只是干扰。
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

// sounds 返回上次调用之后游戏播放过的声音的资源名（音效和音乐），并清空 Host Runtime 里的记录。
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

// close 让游戏收到 EXIT_REQUESTED 和 SHUTDOWN 后退出。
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
