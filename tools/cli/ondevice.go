package main

import (
	"fmt"
	"io"
	"math"
)

// noDrawBudget is a draw budget that no game reaches, so nothing is cut. Games multiply the budget by small numbers in
// 32 bits, so it must not be much larger.
const noDrawBudget = 100_000_000

// deviceUse is how a test script ran on one device with gw test --platform.
type deviceUse struct {
	On      string `json:"on"`
	Frames  int    `json:"frames"`
	Percent int    `json:"percent"` // the largest part of the draw budget that a frame used
	Frame   int    `json:"frame"`   // which frame (counted on across restarts)
	// The frames that draw less than they would without a budget: the game cuts effects there, or the system turned
	// effects from game.json off.
	Cut int `json:"cut"`
	// The most that was cut from a frame, in layers (one layer covers the whole screen once).
	CutLayers float64 `json:"cut_layers"`
}

// onDevice is the check of gw test --platform: the script runs on its own platform and on the device other, each with
// the real budget and with none. The exported state must be the same in all of them, and the draw cost on other must stay
// within its budget. The complete run (states) is the first of the four; it wrote its draw costs to own.DrawLog.
func (r *scriptRun) onDevice(own, other *platform, states []map[string][]byte) bool {
	fail := func(msg string) bool {
		r.tc.Failures = append(r.tc.Failures, testFailure{Command: "--platform", Message: msg})
		return false
	}
	add := func(p platform, id, log, budget string) crossRun {
		check := &crossCheck{on: own.ID, states: states, peak: &testPeak{}, ownPackage: p.Profile != own.Profile,
			why: "what a device can do may change what is drawn or played, never the game state"}
		p.ID, p.DrawLog = id, own.DrawLog+log
		if budget == "" {
			p.DrawBudget = noDrawBudget
		}
		return crossRun{&p, check, budget}
	}
	runs := []crossRun{
		add(*own, own.ID+" without a draw budget", "-full", ""),
		add(*other, other.ID, "-other", other.ID),
		add(*other, other.ID+" without a draw budget", "-other-full", ""),
	}
	if !r.cross(runs) {
		return false
	}
	for _, d := range []struct {
		on, log string
		peak    *testPeak
	}{{own.ID, own.DrawLog, r.tc.Peak}, {other.ID, own.DrawLog + "-other", runs[1].check.peak}} {
		real, err := readDrawLog(d.log)
		full, err2 := readDrawLog(d.log + "-full")
		if err != nil || err2 != nil || len(real) != len(full) || d.peak.DrawBudget == 0 || d.peak.pixels == 0 {
			return fail(fmt.Sprintf("cannot compare the draw cost on %s: %d frames with the budget, %d without", d.on, len(real), len(full)))
		}
		r.tc.Devices = append(r.tc.Devices, compareCosts(d.on, real, full, d.peak))
	}
	return true
}

// compareCosts compares the draw cost of every frame with the budget of the device and without one.
func compareCosts(on string, real, full []uint32, peak *testPeak) deviceUse {
	u := deviceUse{On: on, Frames: len(real)}
	for i, cost := range real {
		if percent := int(uint64(cost) * 100 / uint64(peak.DrawBudget)); percent > u.Percent {
			u.Percent, u.Frame = percent, i
		}
		if cost < full[i] {
			u.Cut++
			u.CutLayers = max(u.CutLayers, math.Ceil(float64(full[i]-cost)*100/float64(peak.pixels))/100)
		}
	}
	return u
}

// printDevices writes one line for each device of gw test --platform.
func printDevices(w io.Writer, tc *testCase) {
	for _, u := range tc.Devices {
		cut := "nothing cut"
		if u.Cut > 0 {
			cut = fmt.Sprintf("effects cut in %d of %d frames, up to %.2f layers", u.Cut, u.Frames, u.CutLayers)
		}
		fmt.Fprintf(w, "     on %s: at most %d%% of the draw budget (frame %d), %s\n", u.On, u.Percent, u.Frame, cut)
	}
}
