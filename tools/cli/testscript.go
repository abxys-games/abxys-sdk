package main

import (
	"encoding/hex"
	"fmt"
	"slices"
	"strconv"
	"strings"
)

// Test scripts (tests/*.test in a game project). Each line is one command, and # starts a comment:
//
//	seed 42              random seed (default 1), only before the first press, hold, wait or match
//	platform rg34xx      run with the device description of this platform (chosen by the profile of the game if omitted:
//	                     gnw-zelda for classic, rg34xx for modern). Same position as seed.
//	                     snapshot compares the picture on the screen of this platform
//	screen hd            run in this screen mode (pixel, hd or native, which the game must have in screens in
//	                     game.json); the highest one available if omitted. screen native 16:9 runs native on a screen
//	                     exactly as large as the canvas of that ratio (4:3, 3:2, 16:9). Same position as seed
//	press a              press once: hold for 1 frame, then release for 1 frame (2 frames in total)
//	hold right 10        hold for a number of frames; use + for several buttons at once, for example hold a+right 5
//	wait 30              run a number of frames without buttons
//	expect score == 3    check an integer exported by the game with gw_export_int; comparisons are == != < <= > >=
//	expect sound jump    the game played the sound called jump (a sound effect or music; the name is the asset name)
//	                     during the last press, hold or wait
//	expect nosound jump  it was not played during the last press, hold or wait
//	snapshot title       compare the current picture with tests/golden/title.png pixel by pixel (gw test --update
//	                     creates or updates the reference image)
//	restart              simulate a power cut and power-on: the game starts again from INIT and the save data is kept
//	reopen               exit the game normally and open it again: send EXIT_REQUESTED and SHUTDOWN (the game can save
//	                     then), then start from INIT
//	menu                 open and close the system menu (GAME button): the game gets GW_EVENT_MENU_CLOSED before the
//	                     next frame
//	sleep                sleep and wake up (power button): the game gets GW_EVENT_RESUME before the next frame
//	language zh-Hans     change the system language (en or zh-Hans, default en): gw_language() returns it from now on,
//	                     also after a restart. For reference images in each language; it must be in languages in
//	                     game.json. If the game has asked for the language, gw test runs the script again in each of its
//	                     languages (language then has no effect), and the exported state must be the same
//	powercut [50]        cut the power when the next save has written this percentage, then restart automatically
//	                     (checks that save data survives a power cut)
//	print [x y]          write the current values of these exports (all if omitted) to the test report
//	watch [x y]          from now on write these exports to the test report after every frame; watch alone stops it
//	sheet walk [4]       from now on capture every 4 frames (1 if omitted) and put the pictures together in
//	                     build/test/<script>-walk.png (each cell shows its frame number, at most 64 cells), for people
//	                     and AI to look at animations; written at a sheet without a name or at the end of the script. It
//	                     is not compared with a reference image
//	match duel 2 [cpu 1] [data@0 0a01]
//	                     the game starts again and plays a match in this mode from netplay in game.json: 2 seats, with
//	                     the seats after cpu filled by the CPU. data@SEAT is the data that this seat brings to the match
//	                     (hex, at most 16 bytes). Teams take consecutive seats
//	press@1 a, hold@1 right 10
//	                     press buttons for seat 1 (only a match has seats above 0); without @ it is seat 0
//	leave@1              seat 1 leaves from the next frame on (disconnected or quit): the game gets GW_EVENT_SEAT_LEFT
//	                     and hands the seat over to the CPU
//
// A script with a match runs once with each human seat as the local one (me in gw_match), and the state hashes
// that the game passes to gw_match_check must be the same. The report has the result that the game gives to
// gw_match_end.
// After a failed expect or snapshot the script continues, and the report lists all failures; only errors such
// as a crash of the game stop it.
// Button names: up down left right a b start select x y l1 r1 l2 r2.

// usesMatch reports whether the script has a match command.
func (s *testScript) usesMatch() bool {
	return slices.ContainsFunc(s.cmds, func(c testCmd) bool { return c.op == "match" })
}

// humanSeats returns the human seats of the first match command.
func (s *testScript) humanSeats() []int {
	for _, c := range s.cmds {
		if c.op == "match" {
			var out []int
			for seat := 0; seat < c.n; seat++ {
				if !slices.Contains(c.cpu, seat) {
					out = append(out, seat)
				}
			}
			return out
		}
	}
	return nil
}

// pressed returns all buttons that the script presses, as a bit mask.
func (s *testScript) pressed() uint32 {
	var mask uint32
	for _, c := range s.cmds {
		if c.op == "press" || c.op == "hold" {
			mask |= c.buttons
		}
	}
	return mask
}

// usesLanguage reports whether the script has a language command.
func (s *testScript) usesLanguage() bool {
	return slices.ContainsFunc(s.cmds, func(c testCmd) bool { return c.op == "language" })
}

type testCmd struct {
	line    int
	text    string
	op      string
	buttons uint32
	n       int
	key     string
	cmp     string
	value   int64
	name    string
	keys    []string // print and watch
	seat    int      // seat of press@, hold@ and leave@
	cpu     []int    // match: seats filled by the CPU
	data    [][]byte // match: data that each seat brings to the match
}

var buttonBits = map[string]uint32{"up": 1 << 0, "down": 1 << 1, "left": 1 << 2, "right": 1 << 3,
	"a": 1 << 4, "b": 1 << 5, "start": 1 << 6, "select": 1 << 7,
	"x": 1 << 8, "y": 1 << 9, "l1": 1 << 10, "r1": 1 << 11, "l2": 1 << 12, "r2": 1 << 13}

func parseButtons(s string) (uint32, error) {
	var b uint32
	for _, name := range strings.Split(s, "+") {
		bit, ok := buttonBits[name]
		if !ok {
			return 0, fmt.Errorf("unknown button %q (use up down left right a b start select x y l1 r1 l2 r2, joined with +)", name)
		}
		b |= bit
	}
	return b, nil
}

// testScript is a parsed test script.
type testScript struct {
	cmds     []testCmd
	seed     uint32
	platform string // name of a platform, empty for the default of the profile
	screen   string // screen mode ("pixel", "hd" or "native"), empty for the highest one available
	ratio    string // native ratio given after screen native ("4:3", "3:2" or "16:9"), empty for the one that the screen of the platform uses
}

func parseTestScript(file, src string) (script *testScript, err error) {
	var cmds []testCmd
	seed, plat, screen, ratio := uint32(1), "", "", "" // without a platform it is chosen by profile (platformFor)
	acted := false
	for i, raw := range strings.Split(src, "\n") {
		text := raw
		if c := strings.IndexByte(text, '#'); c >= 0 {
			text = text[:c]
		}
		f := strings.Fields(text)
		if len(f) == 0 {
			continue
		}
		c := testCmd{line: i + 1, text: strings.Join(f, " "), op: f[0]}
		bad := func(format string, a ...any) error {
			return fmt.Errorf("%s:%d: %s", file, c.line, fmt.Sprintf(format, a...))
		}
		if op, seat, found := strings.Cut(c.op, "@"); found {
			v, err := strconv.Atoi(seat)
			if err != nil || v < 0 || v >= maxSeats || (op != "press" && op != "hold" && op != "leave") {
				return nil, bad("%q: only press, hold and leave take a seat, @0 to @%d", c.op, maxSeats-1)
			}
			c.op, c.seat = op, v
		} else if c.op == "leave" {
			return nil, bad("leave needs a seat, for example leave@1")
		}
		count := func(s string) (int, error) {
			n, err := strconv.Atoi(s)
			if err != nil || n < 1 || n > 1000000 {
				return 0, bad("%q is not a frame count", s)
			}
			return n, nil
		}
		switch {
		case c.op == "seed" && len(f) == 2:
			if acted {
				return nil, bad("seed must come before the first press, hold or wait")
			}
			v, err := strconv.ParseUint(f[1], 0, 32)
			if err != nil {
				return nil, bad("bad seed %q", f[1])
			}
			seed = uint32(v)
			continue
		case c.op == "platform" && len(f) == 2:
			if acted {
				return nil, bad("platform must come before the first press, hold or wait")
			}
			if strings.HasSuffix(f[1], ".json") { // a device description file can only be given with --platform: the script may come from someone else (a remixed project), so do not read files for it
				return nil, bad("platform %q must be the name of a platform", f[1])
			}
			plat = f[1]
			continue
		case c.op == "screen" && (len(f) == 2 || (len(f) == 3 && f[1] == "native")):
			if acted {
				return nil, bad("screen must come before the first press, hold or wait")
			}
			if !slices.Contains(screenModes, f[1]) {
				return nil, bad("screen must be pixel, hd or native, not %q", f[1])
			}
			screen = f[1]
			if len(f) == 3 {
				if ratioByName(f[2]) == nil {
					return nil, bad("screen native takes 4:3, 3:2 or 16:9, not %q", f[2])
				}
				ratio = f[2]
			}
			continue
		case c.op == "press" && len(f) == 2:
			if c.buttons, err = parseButtons(f[1]); err != nil {
				return nil, bad("%v", err)
			}
		case c.op == "hold" && len(f) == 3:
			if c.buttons, err = parseButtons(f[1]); err != nil {
				return nil, bad("%v", err)
			}
			if c.n, err = count(f[2]); err != nil {
				return nil, err
			}
		case c.op == "wait" && len(f) == 2:
			if c.n, err = count(f[1]); err != nil {
				return nil, err
			}
		case c.op == "expect" && len(f) == 3 && (f[1] == "sound" || f[1] == "nosound"):
			c.op, c.name = f[1], f[2]
		case c.op == "expect" && len(f) == 4:
			c.key, c.cmp = f[1], f[2]
			if !strings.Contains(" == != < <= > >= ", " "+c.cmp+" ") {
				return nil, bad("unknown comparison %q (use == != < <= > >=)", c.cmp)
			}
			if c.value, err = strconv.ParseInt(f[3], 0, 64); err != nil {
				return nil, bad("expect compares with an integer, got %q", f[3])
			}
		case c.op == "snapshot" && len(f) == 2:
			c.name = f[1]
			if strings.ContainsAny(c.name, "/\\.") {
				return nil, bad("snapshot names are plain words like 'title'")
			}
		case c.op == "print" || c.op == "watch":
			c.keys = f[1:]
		case c.op == "sheet" && len(f) <= 3:
			c.n = 1
			if len(f) >= 2 {
				c.name = f[1]
				if strings.ContainsAny(c.name, "/\\.") {
					return nil, bad("sheet names are plain words like 'walk'")
				}
			}
			if len(f) == 3 {
				v, err := strconv.Atoi(f[2])
				if err != nil || v < 1 || v > 1000 {
					return nil, bad("sheet takes a name and how many frames apart the pictures are, for example 'sheet walk 4'")
				}
				c.n = v
			}
		case c.op == "language" && len(f) == 2:
			if c.n = slices.Index(languageCodes, f[1]); c.n < 0 {
				return nil, bad("language must be %s, not %q", strings.Join(languageCodes, " or "), f[1])
			}
		case c.op == "leave" && len(f) == 1:
		case c.op == "match" && len(f) >= 3:
			c.name = f[1]
			if c.n, err = strconv.Atoi(f[2]); err != nil || c.n < 1 || c.n > maxSeats {
				return nil, bad("match takes a mode and 1 to %d seats, for example 'match duel 2'", maxSeats)
			}
			c.data = make([][]byte, maxSeats)
			for k := 3; k < len(f); k++ {
				if s, ok := strings.CutPrefix(f[k], "data@"); ok {
					v, err := strconv.Atoi(s)
					if err != nil || v < 0 || v >= c.n || k+1 >= len(f) {
						return nil, bad("data@SEAT HEX: seat 0 to %d, then the bytes in hex", c.n-1)
					}
					b, err := hex.DecodeString(f[k+1])
					if err != nil || len(b) > 16 {
						return nil, bad("data@%d: at most 16 bytes in hex, got %q", v, f[k+1])
					}
					c.data[v] = b
					f[k+1] = "data@" // already read; the loop below that looks for cpu seats skips it
					k++
				}
			}
			inCPU := false
			for _, w := range f[3:] {
				switch {
				case w == "cpu":
					inCPU = true
				case strings.HasPrefix(w, "data@"):
					inCPU = false
					continue
				case inCPU:
					v, err := strconv.Atoi(w)
					if err != nil || v < 0 || v >= c.n {
						return nil, bad("cpu lists seats 0 to %d, got %q", c.n-1, w)
					}
					c.cpu = append(c.cpu, v)
				default:
					return nil, bad("match: cannot parse %q (match MODE SEATS [cpu SEAT...] [data@SEAT HEX])", w)
				}
			}
			if len(c.cpu) == c.n {
				return nil, bad("match needs at least one human seat")
			}
		case (c.op == "restart" || c.op == "reopen" || c.op == "menu" || c.op == "sleep") && len(f) == 1:
		case c.op == "powercut" && len(f) <= 2:
			c.n = 50
			if len(f) == 2 {
				v, err := strconv.Atoi(strings.TrimSuffix(f[1], "%"))
				if err != nil || v < 0 || v > 99 {
					return nil, bad("powercut takes a percentage 0..99")
				}
				c.n = v
			}
		default:
			return nil, bad("cannot parse %q (commands: seed, platform, screen, press, hold, wait, expect, snapshot, restart, reopen, menu, sleep, powercut, print, watch, sheet, match, leave)", c.text)
		}
		acted = acted || c.op == "press" || c.op == "hold" || c.op == "wait" || c.op == "match"
		cmds = append(cmds, c)
	}
	return &testScript{cmds: cmds, seed: seed, platform: plat, screen: screen, ratio: ratio}, nil
}

func compareInt(got int64, cmp string, want int64) bool {
	switch cmp {
	case "==":
		return got == want
	case "!=":
		return got != want
	case "<":
		return got < want
	case "<=":
		return got <= want
	case ">":
		return got > want
	default:
		return got >= want
	}
}
