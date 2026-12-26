package main

import (
	"flag"
	"io"
)

// gwgo 仓库里的 gw 比公开库里的多几条命令和参数：设备、固件、gwemu、启动器、联网对战（范围见 docs/creators.md 的“公开库”）。
// 它们的源文件不导出，在各自的 init 里接到下面这些地方；公开库里这些都是空的，对应的命令和参数就不存在。
// 公开的文件不能直接引用不导出的文件里的东西，由 tests/export/check-export.sh 检查（只用导出的文件编译）。
var (
	// extraCommands 是另外的命令。
	extraCommands []command

	// extraChecks 是 gw doctor 另外的检查，tools 是工具目录，armBin 是 Arm 工具链的 bin 目录。
	extraChecks func(tools, armBin string) []check

	// newRunExtra 给 gw run 加上 --device 和 --online。
	newRunExtra func(fs *flag.FlagSet) *runExtra

	// newRemoteReplay 给 gw replay 加上在 gwemu 和设备上重放的参数。
	newRemoteReplay func(fs *flag.FlagSet) remoteReplay
)

// runExtra 是 gw run 另外的参数和做这些事的函数。
type runExtra struct {
	device    *bool   // --device：在连着的设备上运行
	online    *string // --online：联网对战的模式，空是不联网
	runDevice func(dir string, out *output, res *runResult, log io.Writer)
	runOnline func(bin string, hargs []string, m *manifest, window bool, log *logBuffer, out io.Writer) error
}

// remoteReplay 是在桌面以外的地方重放录制。
type remoteReplay interface {
	// prepare 核对参数，用到时连上设备。id 不是空时，项目其实是一个现成的游戏包，id 是它的游戏 id。
	// 出错时 code 是退出码。
	prepare(res *replayResult) (id string, code int, p *problem)
	// active 说明这次是不是在别处重放。
	active() bool
	// replay 重放 res.File，返回游戏导出的状态；id 是游戏的 id，shot 是截图要写的文件。
	replay(id, shot string, out *output, res *replayResult, live bool, stderr io.Writer) (map[string][]byte, error)
}
