// Package toolchain finds the external tools whose versions gwgo pins, in the same order as
// cmake/arm-none-eabi.cmake.
package toolchain

import (
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
)

// The pinned versions, the same as in the setup script and the CMake check (compared by the tests of gw).
const (
	DesktopKit = "desktop-1" // DESKTOP in tools/make-setup-kits.py
	VideoKit   = "video-1"   // VIDEO in the same file
)

// ArmRelease and GCCVersion are the cross compilers used on this computer: the release of the Arm GNU Toolchain and
// what gcc -dumpversion prints.
var ArmRelease, GCCVersion = CrossGCC(runtime.GOOS + "/" + runtime.GOARCH)

// CrossGCC returns the cross compilers for a system. Macs with an Intel chip use 14.2, the last release Arm made for
// them.
func CrossGCC(host string) (release, gcc string) {
	if host == "darwin/amd64" {
		return "14.2.rel1", "14.2.1" // MAC_X64_ARM in tools/make-setup-kits.py
	}
	return "14.3.rel1", "14.3.1" // tools/setup-toolchain.sh; GWGO_GCC_VERSION in CMakeLists.txt
}

// ToolsDir is the directory where the setup script puts the pinned tools: $GWGO_TOOLS, by default
// ~/.cache/gwgo.
func ToolsDir() string {
	if d := os.Getenv("GWGO_TOOLS"); d != "" {
		return d
	}
	if home, err := os.UserHomeDir(); err == nil {
		return filepath.Join(home, ".cache", "gwgo")
	}
	return ""
}

// ArmBin returns the bin directory of the Arm GNU Toolchain (arm-none-eabi): first the version from the setup
// script, then PATH. It returns an empty string if none is found.
func ArmBin() string {
	return GnuBin("arm-none-eabi")
}

// GnuBin returns the bin directory for one target of the Arm GNU Toolchain (arm-none-eabi, aarch64-none-elf),
// searching in the same order as ArmBin.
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

// Desktop returns the directory of the desktop kit installed by gw setup, or an empty string if it is not
// installed. The kit contains SDL3; on Linux it also has the C compiler bin/cc.
func Desktop() string {
	matches, _ := filepath.Glob(filepath.Join(ToolsDir(), DesktopKit+"-*", "include", "SDL3", "SDL.h"))
	if ToolsDir() == "" || len(matches) == 0 {
		return ""
	}
	return filepath.Dir(filepath.Dir(filepath.Dir(matches[0])))
}

// FFmpeg returns the ffmpeg used to encode preview videos: first the one installed by gw setup, then PATH. It
// returns an empty string if none is found.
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

// IsExecutable reports whether path is an executable regular file.
func IsExecutable(path string) bool {
	st, err := os.Stat(path)
	return err == nil && st.Mode().IsRegular() && st.Mode()&0o111 != 0
}
