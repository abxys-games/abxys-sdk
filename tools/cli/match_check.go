package main

import (
	"encoding/hex"
	"fmt"
	"math/rand"
	"os"
	"strconv"
)

// For a game with online modes, gw test plays a match of each mode by itself: every seat presses random buttons,
// and the same match runs on two "handhelds". One is seat 0 and draws every frame. The other is seat 1 and leaves
// out RENDER for most frames, as a handheld does when it recomputes a wrong guess or catches up after a network
// delay. The state that the game passes to gw_match_check must stay the same on both. Reason: a game that gets
// this wrong has every online match voided. Going back to an earlier frame needs no check of its own: the system
// restores all memory of the game (docs/netplay.md).

const (
	onlineFrames = 3600 // one minute at 60 fps, shorter if the match is decided earlier
	onlineEvery  = 30   // compare the two after this many frames
	onlineLeave  = 1200 // the last seat leaves here (when that leaves at least 2)
	onlineSeed   = 1
)

// onlineInput is the buttons of each seat in each frame. A seat holds a random set for 2 to 20 frames.
func onlineInput(seats int, mask uint32, leave bool) [][]uint16 {
	r := rand.New(rand.NewSource(onlineSeed))
	var bits []uint16
	for b := range 16 {
		if mask&(1<<b) != 0 {
			bits = append(bits, 1<<b)
		}
	}
	held, until := make([]uint16, seats), make([]int, seats)
	frames := make([][]uint16, onlineFrames)
	for f := range frames {
		for s := range seats {
			if f < until[s] {
				continue
			}
			held[s], until[s] = 0, f+2+r.Intn(19)
			for range r.Intn(3) { // none, one or two buttons
				held[s] |= bits[r.Intn(len(bits))]
			}
		}
		frames[f] = append([]uint16(nil), held...)
		if leave && f >= onlineLeave {
			frames[f][seats-1] = 0x8000 // API_SEAT_LEFT
		}
	}
	return frames
}

func runOnlineTest(bin string, m *manifest, assets *assetCache, mode *netMode) *testCase {
	tc := &testCase{Kind: "online", Name: "online/" + mode.ID, Updated: []string{}, Failures: []testFailure{}, Values: []string{}, Log: []string{}}
	defer takeCore(tc)()
	fail := func(frame int, format string, a ...any) *testCase {
		tc.Failures = append(tc.Failures, testFailure{Frame: frame, Message: fmt.Sprintf(format, a...)})
		return tc
	}
	plat, err := loadPlatform(platformFor(m, ""))
	if err != nil {
		return fail(0, "%v", err)
	}
	idx, _ := m.Netplay.mode(mode.ID)
	seats := mode.Teams * mode.TeamSize[1]
	var mask uint32
	for _, b := range m.Buttons {
		mask |= buttonMasks[b]
	}
	mask &^= buttonMasks["start"] // belongs to the system during a match
	input := onlineInput(seats, mask, seats > 2)

	// start runs the game as one of the handhelds: me is its seat.
	start := func(me int) (*hostProc, func(), error) {
		dir, err := os.MkdirTemp("", "gw-online-saves-")
		if err != nil {
			return nil, nil, err
		}
		log := &logBuffer{}
		tier := plat.runTier(m)
		file, p := assets.get(tier)
		var pargs []string
		if p == nil {
			pargs, p = plat.gameArgs(m)
		}
		if p != nil {
			os.RemoveAll(dir)
			return nil, nil, fmt.Errorf("%s", p.Message)
		}
		args := append(append(hostArgs(m, tier, file, dir, onlineSeed), "--today", strconv.Itoa(testDay)), pargs...)
		mb := matchBytes(idx, seats, mode.TeamSize[1], me, make([]bool, maxSeats), make([][]byte, maxSeats))
		h, err := startHost(bin, append(args, "--match", hex.EncodeToString(mb)), log)
		if err != nil {
			os.RemoveAll(dir)
			tc.Log = log.lines(40)
			return nil, nil, err
		}
		return h, func() {
			h.kill()
			os.RemoveAll(dir)
			if len(tc.Failures) > 0 && len(tc.Log) == 0 {
				tc.Log = log.lines(40)
			}
		}, nil
	}
	// run advances h from frame a to b. With skip it draws only one frame in eight.
	run := func(h *hostProc, a, b int, skip bool) (exited bool, err error) {
		for f := a; f < b && !exited && err == nil; f++ {
			if skip && (f%8 == 0 || f%8 == 1) {
				if err = h.draw(f%8 == 0); err != nil {
					break
				}
			}
			_, exited, err = h.seats(1, input[f])
		}
		return exited, err
	}
	// same tells whether the game stays the same up to frame n when seat 1 is this handheld and draws every frame.
	same := func(n int, want string) bool {
		h, stop, err := start(1)
		if err != nil {
			return false
		}
		defer stop()
		if _, err := run(h, 0, n, false); err != nil {
			return false
		}
		ms, err := h.match()
		return err == nil && ms.chain == want
	}

	first, stop0, err := start(0)
	if err != nil {
		return fail(0, "%v", err)
	}
	defer stop0()
	second, stop1, err := start(1)
	if err != nil {
		return fail(0, "%v", err)
	}
	defer stop1()
	for f := 0; f < onlineFrames; f += onlineEvery {
		to := min(f+onlineEvery, onlineFrames)
		var ms [2]matchState
		for i, h := range []*hostProc{first, second} {
			exited, err := run(h, f, to, i == 1)
			if err != nil {
				return fail(to, "%v", err)
			}
			if exited {
				return fail(to, "the game asked to exit during a match: only the system ends a match")
			}
			if ms[i], err = h.match(); err != nil {
				return fail(to, "%v", err)
			}
		}
		tc.Frames = to
		if ms[0].checks == 0 {
			return fail(to, "the game has not called gw_match_check: pass it the state that the logic uses at the end of every game_update")
		}
		if ms[0].chain != ms[1].chain || ms[0].checks != ms[1].checks {
			if same(to, ms[0].chain) {
				return fail(to, "the state passed to gw_match_check differs on a handheld that did not draw every frame: "+
					"game_render must not change anything that the logic uses")
			}
			return fail(to, "the state passed to gw_match_check differs when seat 1 is this handheld and when seat 0 is: "+
				"game logic must never read gw_match.me, only drawing may (the camera, the status bar)")
		}
		if ms[0].ended {
			tc.Values = append(tc.Values, fmt.Sprintf("frame %d: match result: places %s, cleared %d, score %d", to, ms[0].places, ms[0].cleared, ms[0].score))
			break
		}
	}
	tc.Passed = true
	return tc
}
