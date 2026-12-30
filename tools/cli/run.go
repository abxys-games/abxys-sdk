package main

import (
	"encoding/hex"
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

	"github.com/abxys-games/abxys-sdk/internal/fb"
	"github.com/abxys-games/abxys-sdk/tools/assets"
)

// maxAssets is the maximum number of assets in a game package.
const maxAssets = 1024

type screenshotFlag []shotSpec

type shotSpec struct {
	Frame int    `json:"frame"`
	Path  string `json:"path"`
	crop  []int  // --crop: save only this part (x, y, width, height); empty for the whole picture
}

// parseCrop parses the X,Y,WxH of --crop. The part must lie entirely inside the screen (width, height).
func parseCrop(v string, screen []int) ([]int, error) {
	c := make([]int, 4)
	if n, err := fmt.Sscanf(v, "%d,%d,%dx%d", &c[0], &c[1], &c[2], &c[3]); err != nil || n != 4 || c[0] < 0 || c[1] < 0 || c[2] < 1 || c[3] < 1 {
		return nil, fmt.Errorf("--crop wants X,Y,WIDTHxHEIGHT in screen pixels, for example 232,112,256x256, got %q", v)
	}
	if c[0]+c[2] > screen[0] || c[1]+c[3] > screen[1] {
		return nil, fmt.Errorf("--crop %s is not inside the %dx%d screen", v, screen[0], screen[1])
	}
	return c, nil
}

func (s *screenshotFlag) String() string { return "" }

func (s *screenshotFlag) Set(v string) error {
	n, path, ok := strings.Cut(v, ":")
	f, err := strconv.Atoi(n)
	if !ok || err != nil || f < 1 || path == "" {
		return fmt.Errorf("--screenshot wants FRAME:FILE.png with FRAME >= 1, got %q", v)
	}
	*s = append(*s, shotSpec{Frame: f, Path: path})
	return nil
}

type runResult struct {
	Project     string     `json:"project"`
	Mode        string     `json:"mode"`
	Seed        uint32     `json:"seed"`
	Frames      int        `json:"frames"`
	Exited      bool       `json:"exited"`
	Screenshots []shotSpec `json:"screenshots"`
	Sheet       *sheetSpec `json:"sheet,omitempty"`
	// Record is the stretch of picture and sound recorded with --record.
	Record *recordSpec `json:"record,omitempty"`
	// Highest use of each resource in a headless run (the same as reported by gw test).
	Peak *testPeak `json:"peak,omitempty"`
	// State is the state that the game exported with export_state at the end of a headless run. The values are
	// the raw bytes in hex.
	State map[string]string `json:"state,omitempty"`
	Log   []string          `json:"log"`
}

// noScreen reports whether a window cannot be opened here: Linux without a desktop.
func noScreen() bool {
	for _, v := range []string{"DISPLAY", "WAYLAND_DISPLAY", "SDL_VIDEODRIVER", "SDL_VIDEO_DRIVER"} {
		if os.Getenv(v) != "" {
			return false
		}
	}
	return runtime.GOOS == "linux"
}

func cmdRun(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("run")
	headless := fs.Bool("headless", false, "run without a window, as fast as possible")
	frames := fs.Int("frames", 0, "stop after this many frames (headless default 60; window default: until closed)")
	seed := fs.Uint("seed", 1, "random seed given to the game")
	platID := fs.String("platform", "", "the device description: a platform name or a profile.json (sets the screen size and buttons; "+
		"on a larger screen the picture is scaled by a whole number and centered). Default: gnw-zelda for classic-tier games, rg34xx for modern-tier ones")
	width := fs.Int("width", 0, "modern-tier games: the picture width, 240 to 427 (default: from the screen's aspect ratio), "+
		"to see the game on other screens: 240 (1:1), 320 (4:3), 360 (3:2), 427 (16:9)")
	language := fs.String("language", "en", "the system language gw_language() returns: "+strings.Join(languageCodes, " or "))
	screenMode := fs.String("screen-mode", "", "modern-tier games: the screen mode, pixel, hd or native (the game must list it in "+
		"\"screens\" in game.json; default: the highest one the game and the device both have)")
	ratio := fs.String("ratio", "", "modern-tier games: run the native version for this screen ratio, 4:3, 3:2 or 16:9, on a screen "+
		"exactly that canvas (640x480, 720x480, 853x480); the game must list the ratio in \"screens\"")
	sheetArg := fs.String("sheet", "", "headless: save frames FROM to TO (every EVERY-th) side by side in one PNG, each labeled with its frame number: "+
		"FROM-TO[/EVERY]:FILE.png, for example 1-60/5:walk.png (at most 64 frames)")
	recordArg := fs.String("record", "", "headless: write the screen and sound of frames FROM to TO to DIR (video.bgr0, audio.s16le, record.json): "+
		"FROM-TO:DIR, for example 600-1500:build/demo (uncompressed: about 80 MB for each second at 720x480 and 60 fps)")
	matchMode := fs.String("match", "", "run as a match of this game.json netplay mode: you are seat 0, the other seats are CPUs (no network)")
	matchSeats := fs.Int("seats", 0, "with --match: how many seats (default: the fewest the mode allows)")
	extra := &runExtra{device: new(bool), online: new(string)}
	if newRunExtra != nil {
		extra = newRunExtra(fs)
	}
	var shots screenshotFlag
	fs.Var(&shots, "screenshot", "save the screen after FRAME frames as a PNG: FRAME:FILE.png (repeatable; one in window mode)")
	cropArg := fs.String("crop", "", "headless: save only this part of the screen in each --screenshot, X,Y,WIDTHxHEIGHT in pixels: 232,112,256x256 is a cover from the middle of 720x480")
	pos, code, done := parseArgs(fs, "run", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("run")
	res := &runResult{Project: dir, Mode: "window", Seed: uint32(*seed), Screenshots: []shotSpec{}, Log: []string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			fmt.Fprintf(w, "ran %d frames (%s, seed %d)", res.Frames, res.Mode, res.Seed)
			if res.Exited {
				fmt.Fprint(w, ", the game requested exit")
			}
			fmt.Fprintln(w)
			for _, s := range res.Screenshots {
				fmt.Fprintf(w, "screenshot after frame %d: %s\n", s.Frame, s.Path)
			}
			if res.Sheet != nil {
				fmt.Fprintf(w, "sheet of %d frames: %s\n", len(res.Sheet.Frames), res.Sheet.Path)
			}
			if r := res.Record; r != nil {
				fmt.Fprintf(w, "recorded %d frames from frame %d (%d distinct, %dx%d @ %d fps, sound %d Hz mono): %s\n",
					r.Frames, r.From, r.DistinctFrames, r.Width, r.Height, r.FPS, r.SampleRate, r.Dir)
			}
		})
	}
	m, p := loadManifest(dir)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	if *extra.device {
		log := io.Writer(io.Discard)
		if !*jsonOut {
			log = stderr
		}
		extra.runDevice(dir, out, res, log)
		return finish()
	}
	if *headless {
		res.Mode = "headless"
		if *frames == 0 {
			*frames = 60
		}
	} else if len(shots) > 1 || *sheetArg != "" || *recordArg != "" || *cropArg != "" {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "window mode takes at most one --screenshot and no --sheet, --record or --crop",
			Fix: "use --headless for several screenshots, a sheet or a cropped picture"})
		return finish()
	} else if noScreen() {
		p := problem{Code: "run.no_screen", Message: "this machine has no screen to open a window on (a cloud environment or a remote machine)",
			Fix: "do not install a desktop: send the game to the player's handheld with 'gw preview', or show them pictures from 'gw run --headless --frames 120 --screenshot 60:shot.png'"}
		if inWSL() {
			p.Message = "this WSL cannot open windows"
			p.Fix = "run 'wsl --update' and then 'wsl --shutdown' in Windows and try again; or send the game to the player's handheld with 'gw preview'"
		}
		out.fail(exitFailed, p)
		return finish()
	}
	var sheet *sheetSpec
	if *sheetArg != "" {
		var err error
		if sheet, err = parseSheet(*sheetArg); err != nil {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: err.Error()})
			return finish()
		}
		if sheet.To > *frames {
			*frames = sheet.To
		}
	}
	var rec *recordSpec
	if *recordArg != "" {
		var err error
		if rec, err = parseRecord(*recordArg); err != nil {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: err.Error()})
			return finish()
		}
		if err := os.MkdirAll(rec.Dir, 0o755); err != nil {
			out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
			return finish()
		}
		rec.FPS = m.FPS
		if rec.To > *frames {
			*frames = rec.To
		}
	}
	for _, s := range shots {
		if *frames != 0 && s.Frame > *frames {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments",
				Message: fmt.Sprintf("screenshot frame %d is after the last frame %d", s.Frame, *frames)})
			return finish()
		}
	}
	bin, p := buildHost(dir, !*headless)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	saveDir := filepath.Join(dir, "build", "saves")
	if err := os.MkdirAll(saveDir, 0o755); err != nil {
		out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
		return finish()
	}
	log := &logBuffer{}
	if !*jsonOut {
		log.forward = stderr
	}
	plat, err := loadPlatform(platformFor(m, *platID))
	if err != nil {
		out.fail(exitUsage, platformProblem(*platID, err))
		return finish()
	}
	if p := plat.checkTier(m, *width); p != nil {
		out.fail(exitUsage, *p)
		return finish()
	}
	tier := plat.runTier(m)
	assets, p := buildAssets(dir, tier)
	if p != nil {
		out.fail(exitFailed, *p)
		return finish()
	}
	plat.ScreenMode = *screenMode
	if *ratio != "" {
		if prob := plat.useRatio(m, *ratio); prob != nil {
			out.fail(exitUsage, *prob)
			return finish()
		}
	}
	if *cropArg != "" {
		crop, err := parseCrop(*cropArg, plat.Screen)
		if err != nil {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: err.Error()})
			return finish()
		}
		for i := range shots {
			shots[i].crop = crop
		}
	}
	if plat.Language = slices.Index(languageCodes, *language); plat.Language < 0 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("--language %q: use %s", *language, strings.Join(languageCodes, " or "))})
		return finish()
	}
	pargs, prob := plat.gameArgs(m)
	if prob != nil {
		out.fail(exitUsage, *prob)
		return finish()
	}
	hargs := append(hostArgs(m, tier, assets, saveDir, uint32(*seed)), pargs...)
	if *matchMode != "" {
		idx, mode := m.Netplay.mode(*matchMode)
		if mode == nil {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("--match %q: game.json's netplay has no such mode", *matchMode)})
			return finish()
		}
		seats := *matchSeats
		if seats == 0 {
			seats = max(2, mode.Teams*mode.TeamSize[0])
		}
		perTeam, ok := mode.seatsFit(seats)
		if !ok {
			out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("--seats %d: %s has %d teams of %d to %d seats",
				seats, *matchMode, mode.Teams, mode.TeamSize[0], mode.TeamSize[1])})
			return finish()
		}
		cpu := make([]bool, maxSeats)
		for s := 1; s < maxSeats; s++ {
			cpu[s] = true
		}
		hargs = append(hargs, "--match", hex.EncodeToString(matchBytes(idx, seats, perTeam, 0, cpu, make([][]byte, maxSeats))))
	}
	if *extra.online != "" && *matchMode != "" {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "--online and --match cannot go together"})
		return finish()
	}
	if *extra.online != "" {
		res.Mode = "online"
		// With --headless there is no window and nobody presses buttons on this side (for tests).
		err = extra.runOnline(bin, hargs, m, !*headless, log, stderr)
	} else if *headless {
		err = runHeadless(bin, hargs, *frames, shots, sheet, rec, log, res, plat)
	} else {
		err = runWindow(bin, hargs, *frames, shots, log, res, plat)
	}
	res.Log = log.lines(200)
	if err != nil {
		out.fail(exitFailed, problem{Code: "run.failed", Message: err.Error(),
			Fix: "read the log (crash reports from the address and undefined-behavior sanitizers are included)"})
	}
	return finish()
}

func runHeadless(bin string, args []string, frames int, shots []shotSpec, sheet *sheetSpec, rec *recordSpec, log *logBuffer,
	res *runResult, plat *platform) error {
	h, err := startHost(bin, args, log)
	if err != nil {
		return err
	}
	h.screen = [2]int{plat.Screen[0], plat.Screen[1]}
	// Frames to capture: those of --screenshot and --sheet together. Run to each of them in order and capture
	// the picture there.
	at := map[int]bool{}
	for _, s := range shots {
		at[s.Frame] = true
	}
	inSheet := map[int]bool{}
	if sheet != nil {
		for _, f := range sheet.want() {
			at[f], inSheet[f] = true, true
		}
	}
	// Recording: start after frame FROM-1 has run and stop after frame TO has run.
	stopAt := map[int]bool{}
	for f := range at {
		stopAt[f] = true
	}
	if rec != nil {
		stopAt[rec.From-1], stopAt[rec.To] = true, true
	}
	var stops []int
	for f := range stopAt {
		stops = append(stops, f)
	}
	sort.Ints(stops)
	var tiles []*fb.Frame
	var labels []string
	recording := false
	for _, f := range stops {
		n, exited, err := h.step(f-res.Frames, 0)
		res.Frames, res.Exited = n, exited
		if err != nil {
			return err
		}
		if rec != nil && f == rec.From-1 && !exited {
			if err := h.record(rec.Dir); err != nil {
				return err
			}
			recording = true
		}
		if rec != nil && f == rec.To && recording {
			if err := h.record(""); err != nil {
				return err
			}
			recording = false
		}
		if exited {
			break
		}
		if !at[f] {
			continue
		}
		img, err := h.shot()
		if err != nil {
			return err
		}
		for _, s := range shots {
			if s.Frame == f {
				part := img
				if c := s.crop; c != nil {
					if part, err = img.Crop(c[0], c[1], c[2], c[3]); err != nil {
						return err
					}
				}
				if err := part.WritePNG(s.Path); err != nil {
					return err
				}
				res.Screenshots = append(res.Screenshots, s)
			}
		}
		if inSheet[f] {
			tiles = append(tiles, img)
			labels = append(labels, fmt.Sprintf("frame %d", f))
			sheet.Frames = append(sheet.Frames, f)
		}
	}
	if sheet != nil {
		if err := contactSheet(tiles, labels).WritePNG(sheet.Path); err != nil {
			return err
		}
		if sheet.Frames == nil {
			sheet.Frames = []int{}
		}
		res.Sheet = sheet
	}
	if recording {
		if err := h.record(""); err != nil {
			return err
		}
	}
	if rec != nil {
		if err := rec.finish(h.screen[0], h.screen[1], rec.FPS); err != nil {
			return err
		}
		res.Record = rec
	}
	if !res.Exited && res.Frames < frames {
		n, exited, err := h.step(frames-res.Frames, 0)
		res.Frames, res.Exited = n, exited
		if err != nil {
			return err
		}
	}
	if s, err := h.stats(); err == nil {
		res.Peak = &testPeak{Draw: s.Draw, DrawFrame: s.DrawFrame, DrawBudget: s.DrawBudget, DrawParts: s.Parts, Heap: s.Heap, HeapSize: s.HeapSize, HD: s.HD, HDSize: s.HDSize, HDReads: s.HDReads}
	}
	st, err := h.state()
	if err != nil {
		return err
	}
	res.State = map[string]string{}
	for k, v := range st {
		res.State[k] = hex.EncodeToString(v)
	}
	return h.close()
}

func runWindow(bin string, args []string, frames int, shots []shotSpec, log *logBuffer, res *runResult, plat *platform) error {
	args = append(args, "--window")
	if frames > 0 {
		args = append(args, "--frames", strconv.Itoa(frames))
	}
	var raw string
	if len(shots) == 1 {
		tmp, err := os.MkdirTemp("", "gw-run-")
		if err != nil {
			return err
		}
		defer os.RemoveAll(tmp)
		raw = filepath.Join(tmp, "shot.bgr0")
		args = append(args, "--shot", fmt.Sprintf("%d:%s", shots[0].Frame, raw))
	}
	cmd := exec.Command(bin, args...)
	cmd.Env = hostEnv()
	cmd.Stdout = log
	cmd.Stderr = log
	if err := cmd.Run(); err != nil {
		return fmt.Errorf("the game failed (%v)", err)
	}
	res.Frames = frames
	if raw != "" {
		data, err := os.ReadFile(raw)
		if err != nil {
			return fmt.Errorf("the window closed before frame %d, no screenshot", shots[0].Frame)
		}
		img, err := fb.FromRaw(data, plat.Screen[0], plat.Screen[1])
		if err != nil {
			return err
		}
		if err := img.WritePNG(shots[0].Path); err != nil {
			return err
		}
		res.Screenshots = append(res.Screenshots, shots[0])
	}
	return nil
}

// buildAssetsBlob compiles assets/ into an asset section.
func buildAssetsBlob(dir, tier string) ([]byte, *problem) {
	data, err := packAssets(dir, tier)
	if err != nil {
		return nil, &problem{Code: "assets.failed", Message: err.Error(), Fix: "fix the asset files under assets/"}
	}
	return data, nil
}

// checkNativeAssets checks assets for native mode (the last part of their name is @native): screens in
// game.json must list a screen ratio, which means that the game has a native version. Reason: a game without a
// native version never uses native mode, so these assets would only take up space in its package. Classic games
// are not checked: native assets become empty placeholders in the classic profile (as in the G&W package) and
// take no space, so the code of the templates works in both profiles.
func checkNativeAssets(dir string, list []assets.Asset) error {
	m, p := loadManifest(dir)
	if p != nil {
		return nil // problems in game.json are reported elsewhere
	}
	if _, ratios := m.screenLayers(); ratios != 0 || m.Tier == "classic" {
		return nil
	}
	for _, a := range list {
		if a.Native {
			return fmt.Errorf("assets/%s is for the native screen, but \"screens\" in game.json lists no ratio (\"4:3\", \"3:2\", \"16:9\")", a.Name)
		}
	}
	return nil
}

// buildAssets compiles assets/ for a profile into an asset file and returns its path.
func buildAssets(dir, tier string) (string, *problem) {
	data, p := buildAssetsBlob(dir, tier)
	if p != nil {
		return "", p
	}
	if err := os.MkdirAll(filepath.Join(dir, "build", "host"), 0o755); err != nil {
		return "", &problem{Code: "internal.io", Message: err.Error()}
	}
	path := filepath.Join(dir, "build", "host", "assets-"+tier+".gwa")
	if err := os.WriteFile(path, data, 0o644); err != nil {
		return "", &problem{Code: "internal.io", Message: err.Error()}
	}
	return path, nil
}

// assetDensities is the densities argument for compiling smooth fonts. It is 3 for modern games that support hd
// ("hd" is in screens, which is always so for games with a native version): the glyph outlines are then stored
// too, to be drawn at the scale of the device. Otherwise it is 1: the classic asset section and pixel mode draw
// at 1x.
func assetDensities(dir, tier string) int {
	if tier != "modern" {
		return 1
	}
	if m, p := loadManifest(dir); p == nil {
		if hd, _ := m.screenLayers(); hd {
			return 3
		}
	}
	return 1
}

// packAssets compiles the assets under dir/assets/ for a profile (which determines how image colors are stored)
// and packs them into an asset section. In the asset section of the classic profile, assets for native mode are
// empty placeholders with the same name, so handle numbers stay the same.
func packAssets(dir, tier string) ([]byte, error) {
	list, err := assets.CompileDirDensities(filepath.Join(dir, "assets"), tierCode(tier), assetDensities(dir, tier))
	if err != nil {
		return nil, err
	}
	if err := checkNativeAssets(dir, list); err != nil {
		return nil, err
	}
	// The device keeps the asset directory in system memory, with at most 1024 entries (API_MAX_ASSETS in
	// firmware/runtime/api.h).
	if len(list) > maxAssets {
		return nil, fmt.Errorf("%d assets, the device takes at most %d; merge small images into frames of one sprite", len(list), maxAssets)
	}
	return assets.Pack(list)
}
