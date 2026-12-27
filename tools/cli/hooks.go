package main

import (
	"flag"
	"io"
)

// The gw in the gwgo repository has some more commands and flags than the one in the public repository:
// devices, firmware, gwemu, the launcher and online play (see docs/creators.md for the scope). Their source
// files are not exported; each of them hooks into the places below in its init. In the public repository these
// are all empty, so the commands and flags do not exist.
// Public files must not refer to anything in the files that are not exported. tests/export/check-export.sh
// checks this by compiling only the exported files.
var (
	// extraCommands are the additional commands.
	extraCommands []command

	// extraChecks are additional checks for gw doctor. tools is the tools directory and armBin is the bin
	// directory of the Arm toolchain.
	extraChecks func(tools, armBin string) []check

	// newRunExtra adds --device and --online to gw run.
	newRunExtra func(fs *flag.FlagSet) *runExtra

	// newRemoteReplay adds the flags for replaying in gwemu and on a device to gw replay.
	newRemoteReplay func(fs *flag.FlagSet) remoteReplay
)

// runExtra holds the additional flags of gw run and the functions that carry them out.
type runExtra struct {
	device    *bool   // --device: run on the connected device
	online    *string // --online: the mode for online play, empty for none
	runDevice func(dir string, out *output, res *runResult, log io.Writer)
	runOnline func(bin string, hargs []string, m *manifest, window bool, log *logBuffer, out io.Writer) error
}

// remoteReplay replays a recording somewhere other than on the desktop.
type remoteReplay interface {
	// prepare checks the flags and connects to the device if it is needed. If id is not empty, the project is
	// really a finished game package and id is its game id. On an error, code is the exit code.
	prepare(res *replayResult) (id string, code int, p *problem)
	// active reports whether this replay runs somewhere else.
	active() bool
	// replay replays res.File and returns the state exported by the game. id is the id of the game and shot is
	// the file for the screenshot.
	replay(id, shot string, out *output, res *replayResult, live bool, stderr io.Writer) (map[string][]byte, error)
}
