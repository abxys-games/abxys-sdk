package main

// gw publish hands a version of a game to ABXYS for review (docs/creators.md; see docs/creator-api.md for the
// API). It runs the tests, builds the package, records a demo video, takes the cover, screenshots and key art,
// and uploads them with the store information in store.json. The upload is only a draft: AI asks the
// player whether to submit it, and gw publish --submit does that after a yes. The player can also look at it at
// the given address and submit it there.

import (
	"bytes"
	"encoding/json"
	"fmt"
	"image"
	"image/png"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strings"
	"unicode/utf16"

	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

type publishResult struct {
	Project     string       `json:"project"`
	ID          string       `json:"id"`
	Version     string       `json:"version"`
	Previous    string       `json:"previous_version,omitempty"` // version in game.json before gw raised it: it was not newer than the listed one
	Tests       int          `json:"tests"`                      // number of tests passed
	Uploaded    bool         `json:"uploaded"`
	Number      int          `json:"number,omitempty"`      // the number of the draft: gw publish --submit takes it
	Submitted   bool         `json:"submitted"`             // --submit: it is waiting for review
	URL         string       `json:"url"`                   // where the player can look at the draft
	Jam         *jam         `json:"jam,omitempty"`         // the game jam that this game can enter: ask the player, then pass --jam
	Tell        string       `json:"tell_player,omitempty"` // the one thing to tell or ask the player now
	GnW         bool         `json:"gnw"`                   // the G&W version is included
	Source      bool         `json:"source"`                // the source is attached: other players can remix the game
	Media       string       `json:"media"`                 // directory with the demo video, screenshots and key art: look at them before handing over to the player
	Published   string       `json:"published"`             // the latest listed version, empty if there is none
	Submissions []submission `json:"submissions"`           // --status: earlier submissions, newest first
}

// jam is a game jam that is taking entries.
type jam struct {
	ID int    `json:"id"`
	En string `json:"title_en"`
	Zh string `json:"title_zh"`
}

// submission is one submission.
type submission struct {
	Number      int     `json:"number"`
	Version     string  `json:"version"`
	State       string  `json:"state"` // draft, pending, approved, rejected or withdrawn
	URL         string  `json:"url"`
	SubmittedAt *string `json:"submitted_at"`
	DecidedAt   *string `json:"decided_at"`
	Reasons     []struct {
		Code string `json:"code"`
		En   string `json:"en"`
		Zh   string `json:"zh"`
	} `json:"reasons"`
	Note *string `json:"note"` // what the reviewer wrote to the author
}

// listing is store.json in the project: the information about the game on ABXYS. It is not put in the game
// package.
type listing struct {
	Category  string `json:"category"`
	TaglineEn string `json:"tagline_en"`
	TaglineZh string `json:"tagline_zh"`
	SummaryEn string `json:"summary_en"`
	SummaryZh string `json:"summary_zh"`
	Demo      int    `json:"demo"`  // the second after power-on at which the demo video starts
	Price     int    `json:"price"` // price in credits, 0 is free
	Trial     int    `json:"trial"` // minutes of free trial for a game with a price
	// Remixes (docs/abxys.md): source submits the source too, so that other players can remix the game.
	// remix_of is the number of the game that this one is a remix of (written by gw remix), and changes lists
	// what was changed. A remix always includes its source.
	Source  bool     `json:"source"`
	RemixOf int      `json:"remix_of"`
	Changes []string `json:"changes"`
}

const (
	listingFile = "store.json"
	demoSeconds = 15  // length of the demo video
	demoDefault = 12  // where recording starts if demo is omitted: demo mode starts after about 10 seconds without input
	demoLatest  = 600 // highest value of demo
	priceMin    = 100 // range of prices, in credits
	priceMax    = 1000
	trialUsual  = 10 // minutes of trial if trial is omitted
)

// trials are the trial lengths to choose from, in minutes.
var trials = []int{5, 10, 20}

// categories are the categories on ABXYS (the same list as in the service).
var categories = []string{"action", "adventure", "arcade", "platformer", "puzzle", "racing", "shooter", "sports", "strategy"}

// loadListing reads and checks store.json, and also checks what publishing needs in game.json. The length
// limits are the same as in the service, so problems are found early, before the tests run.
func loadListing(dir string, m *manifest) (*listing, []problem) {
	path := filepath.Join(dir, listingFile)
	bad := func(format string, a ...any) problem {
		return problem{Code: "publish.listing", Message: fmt.Sprintf(format, a...), Fix: "see guide/publish.md in the project"}
	}
	data, err := os.ReadFile(path)
	if err != nil {
		p := bad("%s is missing: it holds what the game's page on ABXYS says", path)
		p.Fix = "write it with category, tagline_en, tagline_zh, summary_en, summary_zh and demo as guide/publish.md in the project describes, and show the texts to the player"
		return nil, []problem{p}
	}
	l := &listing{Demo: demoDefault}
	dec := json.NewDecoder(bytes.NewReader(data))
	dec.DisallowUnknownFields()
	if err := dec.Decode(l); err != nil {
		return nil, []problem{bad("%s: %v", path, err)}
	}
	// Both files, so that a placeholder in game.json is also found before the tests run.
	out := append(placeholders(dir, listingFile, "publish.placeholder"), placeholders(dir, "game.json", "publish.placeholder")...)
	if !slices.Contains(categories, l.Category) {
		out = append(out, bad("%s: category is %q, must be one of %s", path, l.Category, strings.Join(categories, ", ")))
	}
	for _, f := range []struct {
		name     string
		text     *string
		max      int
		optional bool
	}{
		{"tagline_en", &l.TaglineEn, 120, false}, {"tagline_zh", &l.TaglineZh, 40, false},
		{"summary_en", &l.SummaryEn, 600, false}, {"summary_zh", &l.SummaryZh, 300, false},
	} {
		*f.text = strings.TrimSpace(*f.text)
		if n := len(utf16.Encode([]rune(*f.text))); n > f.max || n == 0 && !f.optional {
			out = append(out, bad("%s: %s has %d characters, must have 1 to %d", path, f.name, n, f.max))
		}
	}
	if l.Demo < 0 || l.Demo > demoLatest {
		out = append(out, bad("%s: demo is %d, must be the second the demo video starts at, 0 to %d", path, l.Demo, demoLatest))
	}
	if l.Price != 0 && (l.Price < priceMin || l.Price > priceMax) {
		out = append(out, bad("%s: price is %d, must be 0 (free) or %d to %d credits", path, l.Price, priceMin, priceMax))
	}
	switch {
	case l.Price == 0 && l.Trial != 0:
		out = append(out, bad("%s: trial is only for games with a price", path))
	case l.Price != 0 && l.Trial == 0:
		l.Trial = trialUsual
	case l.Price != 0 && !slices.Contains(trials, l.Trial):
		out = append(out, bad("%s: trial is %d, must be 5, 10 or 20 minutes", path, l.Trial))
	}
	switch {
	case l.RemixOf < 0:
		out = append(out, bad("%s: remix_of is %d, must be the number of the game this one is a remix of", path, l.RemixOf))
	case l.RemixOf == 0 && len(l.Changes) > 0:
		out = append(out, bad("%s: changes is only for remixes (games made with 'gw remix')", path))
	case l.RemixOf > 0:
		l.Source = true
		var tags []string
		for _, c := range changeTags { // submit them in a fixed order
			if slices.Contains(l.Changes, c) {
				tags = append(tags, c)
			}
		}
		if len(tags) == 0 || len(tags) != len(l.Changes) {
			out = append(out, bad("%s: changes is %q, must list what this remix changes, each once: %s", path, l.Changes, strings.Join(changeTags, ", ")))
		}
		l.Changes = tags
	}
	// A classic game has its G&W code in the universal package, so there is no separate G&W version that could
	// be left out.
	if l.Price != 0 && m.Tier == "classic" && slices.Contains(m.Targets, "armv7em-dp") {
		out = append(out, problem{Code: "publish.price", Message: "a game with a price cannot run on Game & Watch, which cannot check purchases",
			Fix: "set \"targets\" to [\"aarch64\"] in game.json, or remove \"price\" from store.json to make the game free"})
	}
	if m.Cover == "" {
		out = append(out, bad("game.json has no \"cover\""))
	}
	if len(m.Screenshots) == 0 {
		out = append(out, bad("game.json lists no \"screenshots\""))
	}
	if m.Netplay != nil {
		out = append(out, problem{Code: "publish.netplay", Message: "games made by players cannot use online play yet",
			Fix: "remove \"netplay\" from game.json and the online entry from the game's menu"})
	}
	return l, out
}

func cmdPublish(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("publish")
	server := fs.String("server", "", "the ABXYS server (default "+siteURLs[0]+")")
	status := fs.Bool("status", false, "upload nothing; show the drafts, the ones waiting for review and the results")
	submit := fs.Int("submit", 0, "submit the draft with this number for review; only after the player said yes")
	lang := fs.String("lang", "", "with --submit: the language of the email with the result, zh or en")
	jamID := fs.Int("jam", 0, "with --submit: enter this game jam (the id that gw publish gave)")
	pos, code, done := parseArgs(fs, "publish", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("publish")
	res := &publishResult{Project: dir, Submissions: []submission{}}
	out.Result = res
	finish := func() int {
		if !out.OK && !*status && *submit == 0 {
			out.Errors[len(out.Errors)-1].Message += " (nothing was uploaded)"
		}
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printPublish(w, res, *status) })
	}
	fail := func(ps ...problem) int {
		for _, p := range ps {
			out.fail(exitFailed, p)
		}
		return finish()
	}

	if *submit != 0 && (*status || *lang != "zh" && *lang != "en") || *submit == 0 && (*lang != "" || *jamID != 0) {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "--submit takes --lang and --jam, and not --status",
			Fix: "run 'gw publish --submit <number> --lang zh' or '--lang en': the language you speak with the player"})
		return finish()
	}

	m, p := loadManifest(dir)
	if p != nil {
		return fail(*p)
	}
	res.ID, res.Version = m.ID, m.Version
	if p := exampleID(m, "publish"); p != nil {
		return fail(*p)
	}
	var l *listing
	if !*status && *submit == 0 {
		var ps []problem
		if l, ps = loadListing(dir, m); len(ps) > 0 {
			return fail(ps...)
		}
	}
	// Pack the attached source first: if something in the project cannot be packed, the player learns it before
	// the tests and the recording run.
	var source []byte
	if l != nil && l.Source {
		if source, _, p = packSource(dir, m); p != nil {
			return fail(*p)
		}
	}
	c, p := loggedInSite(*server, "publish")
	if p != nil {
		return fail(*p)
	}
	var state struct {
		uploadError
		Published   *string      `json:"published"`
		GnW         bool         `json:"gnw"`
		Submissions []submission `json:"submissions"`
	}
	st, err := c.do("GET", "/api/device/submissions?id="+m.ID, nil, &state)
	if err != nil {
		return fail(offline(err))
	}
	if st != 200 {
		return fail(uploadProblem(c, m, "publish", st, &state.uploadError)...)
	}
	if state.Published != nil {
		res.Published = *state.Published
	}
	if *status {
		res.Submissions = append(res.Submissions, state.Submissions...)
		return finish()
	}
	if *submit != 0 {
		if ps := submitDraft(c, m, res, state.Submissions, *submit, *lang, *jamID); len(ps) > 0 {
			return fail(ps...)
		}
		return finish()
	}
	// A classic game has its G&W code in the universal package, so there is no separate G&W version that could
	// be left out.
	if !state.GnW && m.Tier == "classic" && slices.Contains(m.Targets, "armv7em-dp") {
		return fail(uploadProblem(c, m, "publish", 409, &uploadError{Error: "gnw_not_yet"})...)
	}
	if res.Previous, p = raiseVersion(dir, m, res.Published, "publish", stderr); p != nil {
		return fail(*p)
	}
	res.Version = m.Version

	packed, ok := testAndPack(dir, out, &res.Tests, stderr)
	if !ok {
		return finish()
	}
	res.Media = filepath.Join(dir, "build", "publish")
	shots, p := makeMedia(dir, res.Media, m, l, stderr)
	if p != nil {
		return fail(*p)
	}

	form := newUploadForm()
	form.file("package", packed.Output)
	for _, v := range packed.Devices {
		switch {
		case l.Price != 0:
			fmt.Fprintln(stderr, "the Game & Watch version is left out: that handheld cannot check purchases, and this game has a price")
		case v.Device == gnwModel && state.GnW:
			form.file("package."+v.Device, v.Output)
			res.GnW = true
		default:
			fmt.Fprintln(stderr, "the Game & Watch version is left out: ABXYS takes one only from players who have had a game out for 30 days and have no violations")
		}
	}
	form.file("cover", filepath.Join(dir, m.Cover))
	form.file("video", filepath.Join(res.Media, "demo.mp4"))
	for _, s := range shots {
		form.file("shot", s)
	}
	if m.Art != "" {
		form.file("art", filepath.Join(res.Media, "art.png"))
	}
	if source != nil {
		form.data("source", "source.tar.gz", source)
		res.Source = true
	}
	form.field("meta", l.meta(m))
	if p := tooBig(form.buf.Len(), len(source)); p != nil {
		return fail(*p)
	}
	var r struct {
		uploadError
		submission
		Jam *jam `json:"jam"`
	}
	st, p = form.post(c, "/api/device/submissions", &r, &r.uploadError, stderr)
	if p != nil {
		return fail(*p)
	}
	if st/100 != 2 {
		return fail(uploadProblem(c, m, "publish", st, &r.uploadError)...)
	}
	res.Uploaded, res.Number, res.URL, res.Jam = true, r.Number, r.URL, r.Jam
	res.Tell = askToSubmit(m, l, res)
	return finish()
}

// uploadLimit is the most bytes in one upload. It is a limit of Cloudflare, which refuses a larger request
// before ABXYS sees it, so gw checks it first and says what to do.
const uploadLimit = 100_000_000

// tooBig checks the size of the whole upload; source is how much of it the source archive takes.
func tooBig(total, source int) *problem {
	if total+1024 <= uploadLimit { // the end of the form is not written yet
		return nil
	}
	p := problem{Code: "publish.too_big", Message: fmt.Sprintf("the upload is %.1f MB, more than the %d MB that fit in one", float64(total)/1e6, uploadLimit/1_000_000),
		Fix: "make the images and sounds in assets/ smaller, then run 'gw publish' again"}
	if source > 0 {
		p.Message += fmt.Sprintf("; %.1f MB of it is the source", float64(source)/1e6)
		p.Fix = "make the images and sounds in assets/ or the reference images in tests/ smaller, then run 'gw publish' again"
	}
	return &p
}

// askToSubmit is the question AI asks the player when the draft is uploaded. It holds everything the player
// agrees to with a yes.
func askToSubmit(m *manifest, l *listing, r *publishResult) string {
	s := fmt.Sprintf("%s %s is ready, and this is its page: %s. ", m.Name, m.Version, r.URL)
	if l.Price != 0 {
		s += fmt.Sprintf("It will cost %d credits, with %d minutes to try it for free. ", l.Price, l.Trial)
	} else if r.Published == "" {
		s += "It is free, and stays free once it is out. " // a free game can never become a paid one
	}
	if r.Source {
		s += "Its source comes with it, so other players can remix it. "
	}
	s += "Shall I submit it for review"
	if r.Jam != nil {
		s += fmt.Sprintf(" and enter it in the game jam \"%s\" (%s)", r.Jam.En, r.Jam.Zh)
	}
	return s + "? Once it is approved, everyone can play it."
}

// submitDraft hands the draft with this number to the reviewers. The number is what the player said yes to:
// another computer or another AI may have uploaded a newer draft since. Nothing is built or uploaded again.
func submitDraft(c *siteClient, m *manifest, res *publishResult, list []submission, number int, lang string, jamID int) []problem {
	i := slices.IndexFunc(list, func(s submission) bool { return s.Number == number })
	if i < 0 || list[i].State != "draft" && list[i].State != "pending" {
		return []problem{{Code: "publish.no_draft", Message: fmt.Sprintf("there is no draft %d of %s to submit", number, m.ID),
			Fix: "run 'gw publish --status' to see how it stands; to submit the game as it is now, run 'gw publish' and ask the player again"}}
	}
	if list[i].State == "draft" { // else the answer of the last run got lost, or the player submitted it on the website
		body := map[string]any{"lang": lang}
		if jamID != 0 {
			body["jam"] = jamID
		}
		var r uploadError
		st, err := c.do("POST", fmt.Sprintf("/api/device/submissions/%d/submit", number), body, &r)
		if err != nil {
			return []problem{offline(err)}
		}
		if st/100 != 2 {
			return uploadProblem(c, m, "publish", st, &r)
		}
	}
	res.Number, res.Version, res.URL, res.Submitted = number, list[i].Version, list[i].URL, true
	res.Tell = fmt.Sprintf("%s %s is submitted for review. You get an email with the result.", m.Name, res.Version)
	return nil
}

// meta is the information uploaded with the package.
func (l *listing) meta(m *manifest) string {
	captions := []map[string]string{}
	for _, s := range m.Screenshots {
		captions = append(captions, map[string]string{"zh": s.Caption["zh"], "en": s.Caption["en"]})
	}
	langs := m.Languages
	if len(langs) == 0 {
		langs = []string{"en"}
	}
	out := map[string]any{"category": l.Category, "summary_en": l.SummaryEn, "summary_zh": l.SummaryZh, "tagline_en": l.TaglineEn, "tagline_zh": l.TaglineZh,
		"shots": captions, "languages": langs}
	if m.NameZh != "" {
		out["name_zh"] = m.NameZh
	}
	if l.Price != 0 {
		out["price"], out["trial"] = l.Price, l.Trial
	}
	if l.RemixOf != 0 {
		out["remix_of"], out["changes"] = l.RemixOf, l.Changes
	}
	raw, _ := json.Marshal(out)
	return string(raw)
}

// makeMedia writes the demo video, screenshots and key art to the directory to and returns the screenshot
// files. They have the same specifications as those of official games.
func makeMedia(dir, to string, m *manifest, l *listing, stderr io.Writer) ([]string, *problem) {
	io := func(err error) *problem { return &problem{Code: "internal.io", Message: err.Error()} }
	if err := os.RemoveAll(to); err != nil {
		return nil, io(err)
	}
	if err := os.MkdirAll(to, 0o755); err != nil {
		return nil, io(err)
	}
	golden := func(name string) string { return filepath.Join(dir, "tests", "golden", name+".png") }
	var shots []string
	for i, s := range m.Screenshots {
		file := filepath.Join(to, fmt.Sprintf("shot-%d.png", i+1))
		if err := enlarge(golden(s.Snapshot), file, func(_, h int) int { return max(1, 480/h) }); err != nil {
			return nil, io(err)
		}
		shots = append(shots, file)
	}
	if m.Art != "" {
		// Cards must look sharp on high-density screens: art less than 1000 wide is enlarged 2x.
		if err := enlarge(golden(m.Art), filepath.Join(to, "art.png"), func(w, _ int) int { return 1 + b2i(w < 1000) }); err != nil {
			return nil, io(err)
		}
	}

	fmt.Fprintf(stderr, "recording the demo from second %d...\n", l.Demo)
	raw := filepath.Join(to, "record")
	defer os.RemoveAll(raw)
	from := l.Demo*m.FPS + 1
	var buf bytes.Buffer
	var run runResult
	got := output{Result: &run}
	cmdRun([]string{"--headless", "--record", fmt.Sprintf("%d-%d:%s", from, from+demoSeconds*m.FPS-1, raw), "--json", dir}, &buf, stderr)
	if err := json.Unmarshal(buf.Bytes(), &got); err != nil {
		return nil, io(err)
	}
	if len(got.Errors) > 0 {
		return nil, &got.Errors[0]
	}
	r := run.Record
	if r == nil || r.Frames < demoSeconds*m.FPS {
		return nil, &problem{Code: "publish.demo", Message: "the game ended by itself before the demo video was complete",
			Fix: "the demo mode must keep playing; set \"demo\" in store.json to the second the video should start at"}
	}
	if r.DistinctFrames <= 1 {
		return nil, &problem{Code: "publish.demo", Message: fmt.Sprintf("the screen does not change from second %d to %d when nobody plays", l.Demo, l.Demo+demoSeconds),
			Fix: "add a demo mode that plays by itself after about 10 seconds on the title screen (see guide/publish.md), and set \"demo\" in store.json to the second the video should start at"}
	}
	fmt.Fprintln(stderr, "encoding the demo video...")
	if p := encodeDemo(r, filepath.Join(to, "demo.mp4")); p != nil {
		return nil, p
	}
	return shots, nil
}

func b2i(b bool) int {
	if b {
		return 1
	}
	return 0
}

// enlarge scales a PNG by a whole number, so that pixels stay square.
func enlarge(from, to string, times func(w, h int) int) error {
	f, err := os.Open(from)
	if err != nil {
		return err
	}
	src, err := png.Decode(f)
	f.Close()
	if err != nil {
		return fmt.Errorf("%s: %v", from, err)
	}
	b := src.Bounds()
	k := times(b.Dx(), b.Dy())
	dst := image.NewNRGBA(image.Rect(0, 0, b.Dx()*k, b.Dy()*k))
	for y := range dst.Rect.Dy() {
		for x := range dst.Rect.Dx() {
			dst.Set(x, y, src.At(b.Min.X+x/k, b.Min.Y+y/k))
		}
	}
	var buf bytes.Buffer
	if err := png.Encode(&buf, dst); err != nil {
		return err
	}
	return os.WriteFile(to, buf.Bytes(), 0o644)
}

// encodeDemo encodes a 1280×720 MP4. The picture is scaled to 720 rows (game pictures have a multiple of 240
// rows, so all pixels get the same size), with bars on both sides if the aspect ratio differs. If that does not
// fit, it is scaled by a whole number.
func encodeDemo(r *recordSpec, to string) *problem {
	ffmpeg := toolchain.FFmpeg()
	if ffmpeg == "" {
		return &problem{Code: "publish.no_ffmpeg", Message: "the video encoder is not installed", Fix: "run 'gw setup', then 'gw publish' again"}
	}
	w, h := r.Width*720/r.Height/2*2, 720
	if r.Height%240 != 0 || w > 1280 {
		k := max(1, min(720/r.Height, 1280/r.Width))
		w, h = r.Width*k, r.Height*k
	}
	cmd := exec.Command(ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
		"-f", "rawvideo", "-pixel_format", r.PixelFormat, "-video_size", fmt.Sprintf("%dx%d", r.Width, r.Height), "-framerate", fmt.Sprint(r.FPS),
		"-i", filepath.Join(r.Dir, r.Video),
		"-f", "s16le", "-ar", fmt.Sprint(r.SampleRate), "-ac", "1", "-i", filepath.Join(r.Dir, r.Audio),
		"-vf", fmt.Sprintf("scale=%d:%d:flags=neighbor,pad=1280:720:(ow-iw)/2:(oh-ih)/2:color=0x101418,format=yuv420p", w, h),
		"-c:v", "libx264", "-preset", "medium", "-crf", "20", "-tune", "animation", "-movflags", "+faststart",
		"-c:a", "aac", "-b:a", "96k", "-ar", "44100", "-shortest", to)
	if msg, err := cmd.CombinedOutput(); err != nil {
		return &problem{Code: "publish.encode", Message: fmt.Sprintf("cannot encode the demo video: %v: %s", err, strings.TrimSpace(string(msg))),
			Fix: "run 'gw doctor'; if everything is ok there, send this output to support@abxys.com"}
	}
	return nil
}

func printPublish(w io.Writer, r *publishResult, status bool) {
	if status {
		if r.ID != "" && len(r.Submissions) == 0 {
			fmt.Fprintf(w, "%s has not been uploaded with 'gw publish' yet.\n", r.ID)
		}
		for _, s := range r.Submissions {
			fmt.Fprintf(w, "%s %s: %s\n", r.ID, s.Version, s.explain())
			for _, why := range s.Reasons {
				if why.Code != "other" {
					fmt.Fprintf(w, "  - %s\n", why.En)
				}
			}
			if s.Note != nil {
				fmt.Fprintf(w, "  The reviewer wrote: %s\n", strings.ReplaceAll(*s.Note, "\n", "\n  "))
			}
		}
		return
	}
	if r.Tell != "" {
		fmt.Fprintln(w, r.Tell)
	}
	if r.Uploaded {
		fmt.Fprintf(w, "It is a draft until then. After a yes, run 'gw publish --submit %d --lang zh' or '--lang en'.\n", r.Number)
	}
}

// explain tells the state of a submission and what to do next.
func (s submission) explain() string {
	switch s.State {
	case "draft":
		return "a draft, not submitted yet: " + s.URL
	case "pending":
		return "waiting for review"
	case "approved":
		return "approved and published"
	case "rejected":
		return "sent back; fix what is listed here and run 'gw publish' again"
	case "withdrawn":
		return "withdrawn by the player or replaced by a newer one"
	}
	return s.State
}
