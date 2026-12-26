// Package toolchain 查找 gwgo 固定版本的外部工具，查找顺序与 cmake/arm-none-eabi.cmake 一致。
package toolchain

import (
	"os"
	"os/exec"
	"path/filepath"
)

// 固定的版本，与安装脚本和 CMake 的检查一致（由 gw 的测试比对）。
const (
	ArmRelease = "14.3.rel1" // tools/setup-toolchain.sh
	GCCVersion = "14.3.1"    // CMakeLists.txt 的 GWGO_GCC_VERSION
	DesktopKit = "desktop-1" // tools/make-setup-kits.py 的 DESKTOP
	VideoKit   = "video-1"   // 同上的 VIDEO
)

// ToolsDir 是安装脚本存放固定版本工具的目录：$GWGO_TOOLS，默认 ~/.cache/gwgo。
func ToolsDir() string {
	if d := os.Getenv("GWGO_TOOLS"); d != "" {
		return d
	}
	if home, err := os.UserHomeDir(); err == nil {
		return filepath.Join(home, ".cache", "gwgo")
	}
	return ""
}

// ArmBin 返回 Arm GNU Toolchain（arm-none-eabi）的 bin 目录：先找安装脚本装的版本，再找 PATH；找不到返回空串。
func ArmBin() string {
	return GnuBin("arm-none-eabi")
}

// GnuBin 返回 Arm GNU Toolchain 里某个目标（arm-none-eabi、aarch64-none-elf）的 bin 目录，查找顺序同上。
func GnuBin(triple string) string {
	if tools := ToolsDir(); tools != "" {
		matches, _ := filepath.Glob(filepath.Join(tools, "arm-gnu-toolchain-"+ArmRelease+"-*-"+triple, "bin", triple+"-gcc"))
		for _, m := range matches {
			if IsExecutable(m) {
				return filepath.Dir(m)
			}
		}
	}
	if p, err := exec.LookPath(triple + "-gcc"); err == nil {
		return filepath.Dir(p)
	}
	return ""
}

// Desktop 返回 gw setup 装的桌面包的目录，没装时是空串。里面有 SDL3；Linux 的还有 C 编译器 bin/cc。
func Desktop() string {
	matches, _ := filepath.Glob(filepath.Join(ToolsDir(), DesktopKit+"-*", "include", "SDL3", "SDL.h"))
	if ToolsDir() == "" || len(matches) == 0 {
		return ""
	}
	return filepath.Dir(filepath.Dir(filepath.Dir(matches[0])))
}

// FFmpeg 返回编码演示视频用的 ffmpeg：先找 gw setup 装的，再找 PATH；找不到返回空串。
func FFmpeg() string {
	if tools := ToolsDir(); tools != "" {
		matches, _ := filepath.Glob(filepath.Join(tools, VideoKit+"-*", "bin", "ffmpeg"))
		for _, m := range matches {
			if IsExecutable(m) {
				return m
			}
		}
	}
	p, _ := exec.LookPath("ffmpeg")
	return p
}

// IsExecutable 判断 path 是可执行的普通文件。
func IsExecutable(path string) bool {
	st, err := os.Stat(path)
	return err == nil && st.Mode().IsRegular() && st.Mode()&0o111 != 0
}
