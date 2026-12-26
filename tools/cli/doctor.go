package main

import (
	"context"
	"fmt"
	"io"
	"os/exec"
	"path/filepath"
	"regexp"
	"runtime"
	"strconv"
	"strings"
	"time"

	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

// check 是一项检查的结果。必需项不满足时 status 为 fail，可选项为 warn。
type check struct {
	Name     string `json:"name"`
	Purpose  string `json:"purpose"`
	Required bool   `json:"required"`
	Status   string `json:"status"`
	Want     string `json:"want,omitempty"`
	Version  string `json:"version,omitempty"`
	Path     string `json:"path,omitempty"`
	Message  string `json:"message,omitempty"`
	Fix      string `json:"fix,omitempty"`
	code     string
}

type doctorSummary struct {
	OK   int `json:"ok"`
	Warn int `json:"warn"`
	Fail int `json:"fail"`
}

type doctorResult struct {
	Host     string        `json:"host"`
	ToolsDir string        `json:"tools_dir"`
	Checks   []check       `json:"checks"`
	Summary  doctorSummary `json:"summary"`
}

func cmdDoctor(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("doctor")
	if _, code, done := parseArgs(fs, "doctor", args, 0, stdout, stderr); done {
		return code
	}
	res := runDoctor(true)
	out := newOutput("doctor")
	out.Result = res
	for _, c := range res.Checks {
		if c.Status == "fail" {
			out.fail(exitFailed, problem{Code: c.code, Message: c.Name + ": " + c.Message, Fix: c.Fix})
		}
	}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printDoctor(w, res) })
}

func printDoctor(w io.Writer, res doctorResult) {
	for _, c := range res.Checks {
		detail := c.Version
		if c.Status != "ok" {
			detail = c.Message
		} else if c.Path != "" {
			detail = strings.TrimSpace(detail + "  " + c.Path)
		}
		fmt.Fprintf(w, "%-5s %-12s %s\n", c.Status, c.Name, detail)
		if c.Status == "warn" && c.Fix != "" {
			fmt.Fprintf(w, "      fix: %s\n", c.Fix)
		}
	}
	fmt.Fprintf(w, "%d ok, %d warning(s), %d failed\n", res.Summary.OK, res.Summary.Warn, res.Summary.Fail)
}

// runDoctor 检查做游戏要的；dev 为真时还有只有我们用的（做固件、gwemu）。
func runDoctor(dev bool) doctorResult {
	tools := toolchain.ToolsDir()
	armBin := toolchain.ArmBin()
	res := doctorResult{
		Host:     runtime.GOOS + "/" + runtime.GOARCH,
		ToolsDir: tools,
		Checks: []check{
			checkDeviceGCC("arm-none-eabi"),
			checkDeviceGCC("aarch64-none-elf"),
			checkHostCC(),
			checkSDL3(),
			checkFFmpeg(),
		},
	}
	if dev && extraChecks != nil {
		res.Checks = append(res.Checks, extraChecks(tools, armBin)...)
	}
	for i := range res.Checks {
		c := &res.Checks[i]
		switch {
		case c.Status == "ok":
			res.Summary.OK++
		case c.Required:
			c.Status = "fail"
			res.Summary.Fail++
		default:
			c.Status = "warn"
			res.Summary.Warn++
		}
	}
	return res
}

// checkDeviceGCC 检查一套交叉编译器：aarch64-none-elf 给 Linux 掌机，arm-none-eabi 给 G&W。
func checkDeviceGCC(triple string) check {
	c := check{Name: "arm-gcc", Purpose: "compile games for the Game & Watch, and its firmware", Required: true, Want: toolchain.GCCVersion,
		Fix: "run 'gw setup'"}
	if triple == "aarch64-none-elf" {
		c.Name, c.Purpose = "aarch64-gcc", "compile games for Linux handhelds"
	}
	gcc := triple + "-gcc"
	bin := toolchain.GnuBin(triple)
	if bin == "" {
		return missing(c, gcc+" not found")
	}
	c.Path = filepath.Join(bin, gcc)
	out, err := runTool(c.Path, "-dumpversion")
	if err != nil {
		return broken(c, err)
	}
	c.Version = strings.TrimSpace(out)
	if c.Version != toolchain.GCCVersion {
		c.code = "doctor.bad_version"
		c.Message = fmt.Sprintf("%s is %s, need exactly %s (Arm GNU Toolchain %s)", gcc, c.Version, toolchain.GCCVersion, toolchain.ArmRelease)
		return c
	}
	return ok(c)
}

func checkHostCC() check {
	c := checkVersioned("cc", "compile games for the desktop", true, hostCC(), []string{"--version"}, "",
		hint("run 'gw setup'", "run 'xcode-select --install' and ask the player to click Install in the window that opens; when it is done, run 'gw setup' again"))
	if c.Status == "ok" {
		if err := probeHostCC(); err != nil {
			c.Status, c.Message = "", c.Path+": "+err.Error()
			c.code = "doctor.broken"
			c.Fix = hint("run 'gw setup'", "update the Command Line Tools in System Settings > General > Software Update, then run 'gw setup' again")
		}
	}
	return c
}

// checkVersioned 检查 PATH 里的程序；min 非空时要求版本不低于它。
func checkVersioned(name, purpose string, required bool, prog string, args []string, min, fix string) check {
	c := check{Name: name, Purpose: purpose, Required: required, Fix: fix}
	if min != "" {
		c.Want = ">= " + min
	}
	path, err := exec.LookPath(prog)
	if err != nil {
		return missing(c, prog+" not found in PATH")
	}
	c.Path = path
	out, err := runTool(path, args...)
	if err != nil {
		return broken(c, err)
	}
	c.Version = firstVersion(out)
	if min != "" && (c.Version == "" || compareVersions(c.Version, min) < 0) {
		c.code = "doctor.bad_version"
		c.Message = fmt.Sprintf("%s is %q, need %s or newer", prog, c.Version, min)
		return c
	}
	return ok(c)
}

func checkSDL3() check {
	c := check{Name: "sdl3", Purpose: "run games in a desktop window (gw run without --headless)", Required: false,
		Fix: "run 'gw setup'"}
	if d := toolchain.Desktop(); d != "" {
		c.Path = d
		return ok(c)
	}
	pc, err := exec.LookPath("pkg-config")
	if err != nil {
		return missing(c, "pkg-config not found, cannot locate SDL3")
	}
	out, err := runTool(pc, "--modversion", "sdl3")
	if err != nil {
		return missing(c, "SDL3 not found by pkg-config")
	}
	c.Version = strings.TrimSpace(out)
	return ok(c)
}

func checkFFmpeg() check {
	c := check{Name: "ffmpeg", Purpose: "encode the demo video when publishing a game (gw publish)", Required: false, Fix: "run 'gw setup'"}
	if c.Path = toolchain.FFmpeg(); c.Path == "" {
		return missing(c, "ffmpeg not found")
	}
	out, err := runTool(c.Path, "-hide_banner", "-encoders")
	if err != nil {
		return broken(c, err)
	}
	if !strings.Contains(out, "libx264") {
		return missing(c, c.Path+" cannot encode H.264")
	}
	return ok(c)
}

func ok(c check) check {
	c.Status = "ok"
	c.Message = ""
	c.Fix = ""
	return c
}

func missing(c check, msg string) check {
	c.code = "doctor.not_found"
	c.Message = msg
	return c
}

func broken(c check, err error) check {
	c.code = "doctor.broken"
	c.Message = "cannot run " + filepath.Base(c.Path) + ": " + err.Error()
	return c
}

// hint 按主机系统给出安装命令。
func hint(apt, brew string) string {
	if runtime.GOOS == "darwin" {
		return brew
	}
	return apt
}

// runTool 运行程序并返回输出，最多等 10 秒。
func runTool(path string, args ...string) (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	out, err := exec.CommandContext(ctx, path, args...).CombinedOutput()
	if err != nil {
		if line := firstLine(string(out)); line != "" {
			return "", fmt.Errorf("%v: %s", err, line)
		}
		return "", err
	}
	return string(out), nil
}

func firstLine(s string) string {
	s = strings.TrimSpace(s)
	if i := strings.IndexByte(s, '\n'); i >= 0 {
		s = s[:i]
	}
	return strings.TrimSpace(s)
}

var versionRe = regexp.MustCompile(`\d+\.\d+(?:\.\d+)?`)

// firstVersion 取输出第一行里的第一个版本号。
func firstVersion(out string) string {
	return versionRe.FindString(firstLine(out))
}

// compareVersions 逐段比较点分的数字版本号，缺的段按 0 处理。
func compareVersions(a, b string) int {
	pa, pb := strings.Split(a, "."), strings.Split(b, ".")
	for i := 0; i < len(pa) || i < len(pb); i++ {
		var x, y int
		if i < len(pa) {
			x, _ = strconv.Atoi(pa[i])
		}
		if i < len(pb) {
			y, _ = strconv.Atoi(pb[i])
		}
		if x != y {
			if x < y {
				return -1
			}
			return 1
		}
	}
	return 0
}
