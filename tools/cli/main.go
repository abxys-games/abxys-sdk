// gw 是 gwgo 的开发命令行工具，开发者和 AI Agent 的所有开发操作都通过它完成。
//
// 约定：所有命令都不交互；加 --json 时标准输出只有一个 JSON 对象（格式见 output.go 和 schemas/），
// 否则输出给人看的文本，错误写到标准错误；退出码见下面的常量。
package main

import (
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"slices"
	"strings"
)

// Version 与 CMakeLists.txt 里的 project VERSION 一致，由测试检查。
const Version = "0.2.32"

// 退出码，所有命令通用。
const (
	exitOK       = 0 // 成功
	exitFailed   = 1 // 检查或测试没有通过
	exitUsage    = 2 // 命令或参数用错
	exitInternal = 3 // gw 自身出错
)

type command struct {
	name    string
	summary string
	run     func(args []string, stdout, stderr io.Writer) int
}

// commands 按名字排好，version 和 help 在最后。
func commands() []command {
	all := append([]command{
		{"agents", "rewrite the project's AGENTS.md, CLAUDE.md, GEMINI.md and guide/ for this gw version (--check only reports)", cmdAgents},
		{"assets", "list the compiled assets and draw all images into one overview picture (build/assets.png)", cmdAssets},
		{"build", "cross-compile the game for the device (build/arm/game.elf)", cmdBuild},
		{"cards", "find the handheld cards plugged into this computer: which handheld, which system, can the game go there", cmdCards},
		{"crash", "symbolize a crash report from the device (/system/crash/crash-NNNN.txt)", cmdCrash},
		{"doctor", "check the development environment and print how to fix what is missing", cmdDoctor},
		{"inspect", "show what is inside a .gwp game package and check its CRCs", cmdInspect},
		{"login", "log this computer in to your ABXYS account, to preview games on your own handhelds", cmdLogin},
		{"logout", "log this computer out of ABXYS", cmdLogout},
		{"new", "create a game project from a template (blank, snake or platformer)", cmdNew},
		{"pack", "validate the game and write the .gwp game package", cmdPack},
		{"publish", "test and pack the game, record its demo and upload it as a draft; the player submits it for review on the website (needs gw login)", cmdPublish},
		{"preview", "test and pack the game, then send it to your own handhelds through ABXYS (needs gw login) or copy it to a card (--card)", cmdPreview},
		{"remix", "fetch the source of a game on ABXYS and set it up as a new project of your own (needs gw login)", cmdRemix},
		{"replay", "replay an input recording from the device (/system/replays/last.gwr) and print the state hash", cmdReplay},
		{"run", "run the game in this directory: in a window, or headless with screenshots", cmdRun},
		{"test", "build the game and run its unit tests (tests/*_test.c) and test scripts (tests/*.test)", cmdTest},
		{"setup", "download the compilers and libraries needed to make games (no administrator rights needed)", cmdSetup},
		{"validate", "build for the device and check ABI, relocations, math library use and memory budget", cmdValidate},
	}, extraCommands...)
	slices.SortFunc(all, func(a, b command) int { return strings.Compare(a.name, b.name) })
	return append(all, command{"version", "print the gw version", cmdVersion}, command{"help", "list commands", cmdHelp})
}

func main() {
	os.Exit(run(os.Args[1:], os.Stdout, os.Stderr))
}

func run(args []string, stdout, stderr io.Writer) int {
	if len(args) == 0 {
		printUsage(stderr)
		return exitUsage
	}
	name, rest := args[0], args[1:]
	switch name {
	case "-h", "--help":
		name = "help"
	case "--version":
		name = "version"
	}
	for _, c := range commands() {
		if c.name == name {
			return c.run(rest, stdout, stderr)
		}
	}
	out := newOutput(name)
	out.fail(exitUsage, problem{
		Code:    "usage.unknown_command",
		Message: fmt.Sprintf("unknown command %q", name),
		Fix:     "run 'gw help' to list commands",
	})
	return out.write(hasJSONFlag(rest), stdout, stderr, nil)
}

func printUsage(w io.Writer) {
	fmt.Fprintf(w, "gw %s - gwgo development tool\n\nusage: gw <command> [--json] [flags]\n\ncommands:\n", Version)
	for _, c := range commands() {
		fmt.Fprintf(w, "  %-10s %s\n", c.name, c.summary)
	}
	fmt.Fprintf(w, "\nexit codes: 0 ok, 1 checks failed, 2 usage error, 3 internal error\n")
	fmt.Fprintf(w, "\nto make a game: gw new my-game (or --template snake for a complete example),\n"+
		"then read my-game/AGENTS.md: it explains the API, assets, tests and the rules for the device\n")
}

func cmdHelp(args []string, stdout, stderr io.Writer) int {
	printUsage(stdout)
	return exitOK
}

func cmdVersion(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("version")
	if _, code, done := parseArgs(fs, "version", args, 0, stdout, stderr); done {
		return code
	}
	out := newOutput("version")
	out.Result = map[string]string{"version": Version}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
		fmt.Fprintf(w, "gw %s\n", Version)
	})
}

// newFlagSet 建立命令的参数集，每个命令都带 --json。
func newFlagSet(name string) (*flag.FlagSet, *bool) {
	fs := flag.NewFlagSet(name, flag.ContinueOnError)
	fs.SetOutput(io.Discard)
	return fs, fs.Bool("json", false, "print one JSON object to stdout")
}

// parseArgs 解析参数，允许最多 maxArgs 个位置参数（写在参数前面或后面都行）。
// done 为 true 时，帮助或用法错误已经输出，调用方直接返回 code。
func parseArgs(fs *flag.FlagSet, name string, args []string, maxArgs int, stdout, stderr io.Writer) (pos []string, code int, done bool) {
	for len(args) > 0 && !strings.HasPrefix(args[0], "-") && len(pos) < maxArgs {
		pos, args = append(pos, args[0]), args[1:]
	}
	err := fs.Parse(args)
	if errors.Is(err, flag.ErrHelp) {
		fmt.Fprintf(stdout, "usage: gw %s [flags]\n\nflags:\n", name)
		fs.SetOutput(stdout)
		fs.PrintDefaults()
		return nil, exitOK, true
	}
	if err == nil {
		pos = append(pos, fs.Args()...)
		if len(pos) <= maxArgs {
			return pos, exitOK, false
		}
	}
	msg := ""
	if err != nil {
		msg = err.Error()
	} else {
		msg = "unexpected arguments: " + strings.Join(pos[maxArgs:], " ")
	}
	out := newOutput(name)
	out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: msg, Fix: fmt.Sprintf("run 'gw %s --help'", name)})
	return nil, out.write(hasJSONFlag(args), stdout, stderr, nil), true
}

func hasJSONFlag(args []string) bool {
	for _, a := range args {
		if a == "--json" || a == "-json" || a == "--json=true" || a == "-json=true" {
			return true
		}
	}
	return false
}
