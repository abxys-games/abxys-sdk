package main

// gw preview sends the game to the author's own handhelds to try it (docs/creators.md; see docs/creator-api.md
// for the API). It first asks the service whether the id can be used, then runs gw test and gw pack, and
// uploads only if both pass. With --card it does not use the service but copies the game to the card that the
// player confirmed.

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"mime/multipart"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

type previewResult struct {
	Project   string       `json:"project"`
	ID        string       `json:"id"`
	Version   string       `json:"version"`
	Previous  string       `json:"previous_version,omitempty"` // version in game.json before gw raised it: it was not newer than the last upload (or the copy on the card with --card)
	Tests     int          `json:"tests"`                      // number of tests passed
	Uploaded  bool         `json:"uploaded"`
	Size      int          `json:"size"`
	Handhelds []string     `json:"handhelds"`             // handhelds that will receive it
	Updating  []string     `json:"after_update"`          // handhelds with an old ABXYS: they get it after they update themselves
	Cannot    []cannotPlay `json:"cannot_play"`           // handhelds that cannot play this version, and why
	Card      *cardCopy    `json:"card,omitempty"`        // the card it was copied to (--card)
	GnW       bool         `json:"gnw"`                   // has a G&W version: download it from page and copy it to the card
	Notes     []string     `json:"notes,omitempty"`       // for the AI: what to improve, not a reason to stop
	Tell      string       `json:"tell_player,omitempty"` // the one thing to tell the player now
	Page      string       `json:"page"`                  // my games and previews on the website
}

// cannotPlay is a handheld that cannot play this version.
type cannotPlay struct {
	Name   string `json:"name"`
	Reason string `json:"reason"` // "code": no code for this kind of handheld; "screen": the screen is too small; "sandbox": its system cannot run games made by players safely
}

// explain gives the reason.
func (c cannotPlay) explain() string {
	switch c.Reason {
	case "code":
		return "the game is not built for it"
	case "screen":
		return "its screen is too small"
	case "sandbox":
		return "its system can't run games made by players"
	}
	return "it cannot play this version (" + c.Reason + ")"
}

// uploadProblem turns an error from the service into instructions that AI can follow. cmd is the command being
// run ("preview" or "publish") and also the first part of the error code.
func uploadProblem(c *siteClient, m *manifest, cmd string, status int, e *uploadError) []problem {
	one := func(code, message, fix string) []problem { return []problem{{Code: code, Message: message, Fix: fix}} }
	again := "run 'gw " + cmd + "' again"
	page := c.server + "/devices"
	switch e.Error {
	case "unbound":
		removeAccountFile(tokenFile(c.server))
		return one("account.not_logged_in", "this computer is no longer logged in to ABXYS", "run 'gw login', then "+again)
	case "not_a_computer":
		return one("account.not_a_computer", "ABXYS does not know this login as a computer's", "run 'gw logout' and 'gw login', then "+again)
	case "banned":
		return one("account.banned", "this account cannot publish games on ABXYS; the email sent to the player says why", "ask the player to read that email; replies to it reach ABXYS")
	case "id_taken":
		return one(cmd+".id_taken", fmt.Sprintf("the id %s belongs to someone else", m.ID),
			"choose another id for \"id\" in game.json, with a name of your own in it, for example com.yourname.gamename")
	case "too_many_previews":
		return one("preview.too_many", fmt.Sprintf("the account already has %d games in preview, the most it can have", e.Max),
			"delete the previews you no longer need at "+page)
	case "old_version":
		return one(cmd+".old_version", fmt.Sprintf("version %s is not newer than %s, which ABXYS already has", m.Version, e.Latest), again)
	case "too_many":
		return one(cmd+".too_fast", "too many uploads within a minute", "wait a minute and "+again)
	case "previews_off":
		return one("preview.off", "ABXYS does not take previews at the moment", "try again later; until then play with 'gw run'")
	case "publishing_off":
		return one("publish.off", "ABXYS does not take games for review yet", "try again later; until then play it with 'gw preview'")
	case "paid_off":
		return one("publish.paid_off", "games with a price are not open on ABXYS yet", "remove \"price\" and \"trial\" from store.json to publish it for free, or try again later")
	case "stays_free":
		return one("publish.stays_free", m.ID+" is already out for free and stays free: the people who have it must not lose it", "remove \"price\" and \"trial\" from store.json, then "+again)
	case "delisted":
		return one("publish.delisted", m.ID+" was taken down from ABXYS and cannot be published again", "ask the player to write to support@abxys.com")
	case "too_many_submissions":
		return one("publish.too_many", fmt.Sprintf("%d of the player's games are already drafts or waiting for review, the most there can be", e.Max),
			"wait for the results, or ask the player to delete a draft at "+c.server+"/publish")
	case "name_taken":
		return one("publish.name_taken", "another game on ABXYS already has this name ("+e.ID+")", "agree on another name with the player and change \"name\" or \"name_zh\" in game.json")
	case "gnw_not_yet":
		return one("publish.gnw_not_yet", "ABXYS takes a Game & Watch version only from players who have had a game out for 30 days and have no violations",
			"set \"targets\" to [\"aarch64\"] in game.json for now, then "+again)
	case "no_original":
		return one("publish.no_original", "the game this one is a remix of is no longer on ABXYS, so a new remix of it cannot be published", "tell the player; the game can still be played with 'gw preview'")
	case "no_source":
		return one("publish.no_source", "the game this one is a remix of no longer comes with its source, so a new remix of it cannot be published", "tell the player; the game can still be played with 'gw preview'")
	case "buy_first":
		return one("publish.buy_first", fmt.Sprintf("the game this one is a remix of costs %d credits and has to be bought first", e.Price), "ask the player to buy it on ABXYS, then "+again)
	case "price_low":
		return one("publish.price_low", fmt.Sprintf("a remix cannot cost less than the game it came from, which is %d credits", e.Price), fmt.Sprintf("set \"price\" in store.json to %d or more, then %s", e.Price, again))
	case "remix_fixed":
		return one("publish.remix_fixed", m.ID+" is already out, and which game it is a remix of cannot change after that", "put \"remix_of\" in store.json back as it was when the game came out (or remove it if it had none), then "+again)
	case "jam_closed":
		return one("publish.jam_closed", "the game jam does not take entries any more, or this game cannot enter it", "tell the player, and submit it without --jam if they still want to")
	case "not_a_draft", "try_again", "no_submission":
		return one("publish.changed", "the draft was changed or submitted somewhere else just now", "run 'gw publish --status' to see how it stands")
	case "busy":
		return one("publish.busy", "another upload of this game is still running", "wait a minute and "+again)
	case "bad_package", "bad_submission", "too_big":
		var out []problem
		for _, p := range e.Problems {
			fix := "fix the game and " + again
			switch p.Code {
			case "code", "format", "signature":
				fix = updateGW + ", then " + again
			case "abi":
				fix = "ABXYS supports another version of the SDK: " + updateGW + ", then " + again
			case "size":
				fix = "make the images and sounds in assets/ smaller, then " + again
			case "system_call":
				fix = "remove the inline assembly: games reach the system only through the functions in gw/gw.h"
			case "listing":
				fix = "fix store.json, the cover or the screenshots (see guide/publish.md), then " + again
			}
			out = append(out, problem{Code: cmd + "." + p.Code, Message: p.Message, Fix: fix})
		}
		if len(out) > 0 {
			return out
		}
	}
	return []problem{unexpected("the upload", status, e.Error)}
}

type uploadError struct {
	Error    string `json:"error"`
	ID       string `json:"id"`
	Latest   string `json:"latest"`
	Max      int    `json:"max"`
	Price    int    `json:"price"`
	Problems []struct {
		Code    string `json:"code"`
		Message string `json:"message"`
	} `json:"problems"`
}

// newerVersion reports whether a is newer than b (both are major.minor.patch).
func newerVersion(a, b string) bool {
	va, vb := semver.FindStringSubmatch(a), semver.FindStringSubmatch(b)
	if va == nil || vb == nil {
		return vb == nil
	}
	for i := 1; i <= 3; i++ {
		x, _ := strconv.Atoi(va[i])
		y, _ := strconv.Atoi(vb[i])
		if x != y {
			return x > y
		}
	}
	return false
}

func nextPatch(v string) string {
	s := semver.FindStringSubmatch(v)
	n, _ := strconv.Atoi(s[3])
	return fmt.Sprintf("%s.%s.%d", s[1], s[2], n+1)
}

// setVersion changes version in game.json to v.
func setVersion(dir, v string) error {
	return setManifestString(dir, "version", v)
}

// sub runs another gw command and takes its JSON result. If it fails, its errors are copied to out.
func sub(cmd func([]string, io.Writer, io.Writer) int, dir string, out *output, stderr io.Writer, result any) bool {
	var buf bytes.Buffer
	code := cmd([]string{dir, "--json"}, &buf, stderr)
	got := output{Result: result}
	if err := json.Unmarshal(buf.Bytes(), &got); err != nil {
		out.fail(exitInternal, problem{Code: "internal.json", Message: err.Error()})
		return false
	}
	for _, p := range got.Errors {
		out.fail(code, p)
	}
	return code == exitOK
}

func cmdPreview(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("preview")
	server := fs.String("server", "", "the ABXYS server (default "+siteURLs[0]+")")
	cardID := fs.String("card", "", "copy the game to this card instead of uploading it: a number from 'gw cards', after the player agreed")
	replace := fs.Bool("replace", false, "with --card: replace the published version of the game on the card (ask the player first)")
	pos, code, done := parseArgs(fs, "preview", args, 1, stdout, stderr)
	if done {
		return code
	}
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	out := newOutput("preview")
	res := &previewResult{Project: dir, Handhelds: []string{}, Updating: []string{}, Cannot: []cannotPlay{}}
	out.Result = res
	var m *manifest
	finish := func() int {
		if !out.OK {
			what := " (nothing was uploaded)"
			if *cardID != "" {
				what = " (nothing was copied)"
			}
			out.Errors[len(out.Errors)-1].Message += what
		}
		if out.OK {
			res.Tell = tellPreview(res)
			if m != nil && m.Cover == "" {
				res.Notes = append(res.Notes, "the game has no cover, so it is a blank tile in the list on the handheld: draw one (see guide/publish.md) and send the game again")
			}
		}
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printPreview(w, res) })
	}
	fail := func(ps ...problem) int {
		for _, p := range ps {
			out.fail(exitFailed, p)
		}
		return finish()
	}

	var p *problem
	if m, p = loadManifest(dir); p != nil {
		return fail(*p)
	}
	res.ID, res.Version = m.ID, m.Version
	if p := exampleID(m, "preview"); p != nil {
		return fail(*p)
	}
	if *cardID != "" {
		// Recognize the card before running the tests: if the card is wrong, the player learns it without
		// waiting several minutes.
		c, p := findCard(*cardID, m)
		if p == nil && !*replace {
			p = c.published(m.ID)
		}
		// The version must be newer than the copy on the card. If it is the same, a handheld that is online
		// replaces this unsigned copy with the older signed content from the account, and the change seems to
		// have no effect.
		if p == nil {
			res.Previous, p = raiseVersion(dir, m, c.version(m.ID), "preview", stderr)
		}
		if p != nil {
			return fail(*p)
		}
		res.Version = m.Version
		packed, ok := testAndPack(dir, out, &res.Tests, stderr)
		if !ok {
			return finish()
		}
		if res.Card, p = copyToCard(*cardID, m, packed); p != nil {
			return fail(*p)
		}
		return finish()
	}
	c, p := loggedInSite(*server, "preview")
	if p != nil {
		return fail(*p)
	}
	res.Page = c.server + "/devices"

	// First ask whether the id can be used, rather than learn it after several minutes of tests.
	var state struct {
		uploadError
	}
	st, err := c.do("GET", "/api/device/previews?id="+m.ID, nil, &state)
	if err != nil {
		return fail(offline(err))
	}
	if st != 200 {
		return fail(uploadProblem(c, m, "preview", st, &state.uploadError)...)
	}
	if res.Previous, p = raiseVersion(dir, m, state.Latest, "preview", stderr); p != nil {
		return fail(*p)
	}
	res.Version = m.Version

	packed, ok := testAndPack(dir, out, &res.Tests, stderr)
	if !ok {
		return finish()
	}
	form := newUploadForm()
	form.file("package", packed.Output)
	for _, v := range packed.Devices {
		form.file("package."+v.Device, v.Output)
		res.GnW = res.GnW || v.Device == gnwModel
	}
	var r struct {
		uploadError
		Size      int          `json:"size"`
		Handhelds []string     `json:"handhelds"`
		Updating  []string     `json:"after_update"`
		Cannot    []cannotPlay `json:"cannot_play"`
	}
	st, p = form.post(c, "/api/device/previews", &r, &r.uploadError, stderr)
	if p != nil {
		return fail(*p)
	}
	// The connection broke while receiving the response: the last upload did arrive, and now the service says
	// that it already has this version.
	already := st == 409 && r.Error == "old_version" && r.Latest == m.Version
	if st/100 != 2 && !already {
		return fail(uploadProblem(c, m, "preview", st, &r.uploadError)...)
	}
	res.Uploaded, res.Size = true, r.Size
	res.Handhelds = append(res.Handhelds, r.Handhelds...)
	res.Updating = append(res.Updating, r.Updating...)
	res.Cannot = append(res.Cannot, r.Cannot...)
	return finish()
}

// exampleID rejects com.example. (the default of gw new) and org.example. (used in examples in the
// documentation): an id belongs to the account that uploads it first, so two people who use the same one would
// collide.
func exampleID(m *manifest, cmd string) *problem {
	if !strings.HasPrefix(m.ID, "com.example.") && !strings.HasPrefix(m.ID, "org.example.") {
		return nil
	}
	return &problem{Code: cmd + ".example_id", Message: m.ID + " is only an example id, and the id cannot change after the first upload",
		Fix: "set \"id\" in game.json to one with the player's own name in it, for example com.yourname.gamename"}
}

func loggedInSite(server, cmd string) (*siteClient, *problem) {
	token := readToken(server)
	if token == "" {
		return nil, &problem{Code: "account.not_logged_in", Message: "this computer is not logged in to ABXYS", Fix: "run 'gw login', then 'gw " + cmd + "' again"}
	}
	c := siteFor(server)
	c.token = token
	return c, nil
}

// raiseVersion makes the version in game.json newer than latest, the version on the service or the card. If the
// author did not change it, gw raises the patch number, so that nobody has to remember it. It returns the old
// version if it made a change.
func raiseVersion(dir string, m *manifest, latest, cmd string, stderr io.Writer) (string, *problem) {
	if latest == "" || !semver.MatchString(m.Version) || newerVersion(m.Version, latest) {
		return "", nil
	}
	old, version := m.Version, nextPatch(latest)
	if err := setVersion(dir, version); err != nil {
		return "", &problem{Code: cmd + ".version", Message: err.Error(), Fix: "set \"version\" in game.json to " + version}
	}
	m.Version = version
	fmt.Fprintf(stderr, "game.json: version %s -> %s\n", old, version)
	return old, nil
}

// testAndPack runs the tests and builds the package. It returns true only if both succeed. passed is the number
// of tests that passed.
func testAndPack(dir string, out *output, passed *int, stderr io.Writer) (*packResult, bool) {
	fmt.Fprintln(stderr, "running the tests...")
	var tests testResult
	if !sub(cmdTest, dir, out, stderr, &tests) {
		return nil, false
	}
	*passed = tests.Summary.Passed
	fmt.Fprintf(stderr, "%d tests passed; packing...\n", *passed)
	var packed packResult
	return &packed, sub(cmdPack, dir, out, stderr, &packed)
}

// uploadForm is the multipart body to upload. Errors on the way are kept and reported by post.
type uploadForm struct {
	buf bytes.Buffer
	w   *multipart.Writer
	err error
}

func newUploadForm() *uploadForm {
	f := &uploadForm{}
	f.w = multipart.NewWriter(&f.buf)
	return f
}

func (f *uploadForm) file(field, path string) {
	data, err := os.ReadFile(path)
	if err == nil {
		var part io.Writer
		if part, err = f.w.CreateFormFile(field, filepath.Base(path)); err == nil {
			_, err = part.Write(data)
		}
	}
	if err != nil && f.err == nil {
		f.err = err
	}
}

// data is like file, but with the content given directly.
func (f *uploadForm) data(field, name string, data []byte) {
	part, err := f.w.CreateFormFile(field, name)
	if err == nil {
		_, err = part.Write(data)
	}
	if err != nil && f.err == nil {
		f.err = err
	}
}

func (f *uploadForm) field(name, value string) {
	if err := f.w.WriteField(name, value); err != nil && f.err == nil {
		f.err = err
	}
}

// post uploads the form and tries two more times if the connection breaks. result is the response and e is the
// error in it, cleared before each try.
func (f *uploadForm) post(c *siteClient, path string, result any, e *uploadError, stderr io.Writer) (int, *problem) {
	if err := f.w.Close(); err != nil && f.err == nil {
		f.err = err
	}
	if f.err != nil {
		return 0, &problem{Code: "internal.io", Message: f.err.Error()}
	}
	fmt.Fprintf(stderr, "uploading %.1f MB...\n", float64(f.buf.Len())/1e6)
	c.http.Timeout = 20 * time.Minute // a slow uplink sends some tens of KB per second
	for try := 1; ; try++ {
		*e = uploadError{}
		st, err := c.send("POST", path, f.w.FormDataContentType(), f.buf.Bytes(), result)
		if err == nil {
			return st, nil
		}
		if try == 3 {
			p := offline(err)
			return 0, &p
		}
		fmt.Fprintf(stderr, "the upload was interrupted (%v), trying again...\n", err)
		time.Sleep(time.Duration(try) * 2 * time.Second)
	}
}

func printPreview(w io.Writer, r *previewResult) {
	if r.Uploaded {
		fmt.Fprintf(w, "%s %s is uploaded as a preview: only you can see it.\n", r.ID, r.Version)
	} else if r.Card != nil && r.Card.Copied {
		fmt.Fprintf(w, "%s %s is on the card (%s).\n", r.ID, r.Version, r.Card.File)
	}
	if r.Tell != "" {
		fmt.Fprintln(w, r.Tell)
	} else if r.Uploaded {
		fmt.Fprintln(w, "No handheld gets it: it is not built for them. Add them to \"targets\" in game.json and run 'gw preview' again.")
	}
	for _, n := range r.Notes {
		fmt.Fprintf(w, "note: %s\n", n)
	}
}

// tellPreview is what the player should do now: one action, the fastest way. When a handheld gets the game, the
// others do not matter; the reasons are in the result for the AI.
func tellPreview(r *previewResult) string {
	names := func(list []string) string { return strings.Join(list, ", ") }
	switch c := r.Card; {
	case c != nil && c.Copied:
		say := "Put the card back into the handheld and turn it on."
		if !c.Ejected {
			say = "Eject the card on the computer, put it back into the handheld and turn it on."
		}
		if c.System != "Game & Watch" {
			say += " If it says the game has no platform signature, press A to run it."
		}
		return say
	case !r.Uploaded:
		return ""
	case len(r.Handhelds) > 0:
		return "Sent to your " + names(r.Handhelds) + ". Open ABXYS on it: the game is on the LOCAL page."
	case len(r.Updating) > 0:
		return "Update ABXYS on your " + names(r.Updating) + " first: Settings > System > System update. Then the game arrives by itself."
	case len(r.Cannot) > 0:
		for _, c := range r.Cannot {
			if c.Reason != "code" {
				return "Your " + c.Name + " can't play this game: " + c.explain() + "."
			}
		}
		return "" // not built for these handhelds: for the AI to fix, not for the player to hear
	}
	return "Open ABXYS on your handheld and scan the code on its home page with your phone. Then the game arrives by itself."
}
