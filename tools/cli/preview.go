package main

// gw preview：把游戏发到作者自己的掌机上试玩（docs/creators.md 的“预发布”，接口见 docs/creator-api.md）。
// 先问服务这个 id 能不能用，再跑 gw test 和 gw pack，都通过了才上传。给了 --card 时不经过服务，拷进玩家确认过的那张卡。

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
	Previous  string       `json:"previous_version,omitempty"` // game.json 原来的版本：不比上次上传的（--card 时是卡上那份）新，gw 往上加了一个修订号
	Tests     int          `json:"tests"`                      // 通过的测试
	Uploaded  bool         `json:"uploaded"`
	Size      int          `json:"size"`
	Handhelds []string     `json:"handhelds"`      // 会收到它的掌机
	Cannot    []cannotPlay `json:"cannot_play"`    // 玩不了这一版的掌机和原因
	Card      *cardCopy    `json:"card,omitempty"` // 拷进了哪张卡（--card）
	GnW       bool         `json:"gnw"`            // 带 G&W 版：在 page 下载，拷进卡
	Page      string       `json:"page"`           // 网站上我的游戏和预览
}

// cannotPlay 是玩不了这一版的一台掌机。
type cannotPlay struct {
	Name   string `json:"name"`
	Reason string `json:"reason"` // "system"：掌机上的 ABXYS 太旧；"code"：没有这种掌机的代码；"screen"：屏幕太小
}

// explain 是告诉玩家的原因和怎么办。
func (c cannotPlay) explain() string {
	switch c.Reason {
	case "system":
		return "ABXYS on it is too old for this game: update it on the handheld (Settings, System, System update)"
	case "code":
		return "the game is not built for it: check \"targets\" in game.json"
	case "screen":
		return "its screen is too small for this game"
	}
	return "it cannot play this version (" + c.Reason + ")"
}

// uploadProblem 把服务的错误换成 AI 能照着做的说明；cmd 是在运行的命令（"preview" 或 "publish"），也是错误代码的前半段。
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

// newerVersion 说明 a 比 b 新（都是 主.次.修订）。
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

// setVersion 把 game.json 的 version 换成 v。
func setVersion(dir, v string) error {
	return setManifestString(dir, "version", v)
}

// sub 运行另一条 gw 命令，取它的 JSON 结果；失败时把它的错误搬到 out。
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
	res := &previewResult{Project: dir, Handhelds: []string{}, Cannot: []cannotPlay{}}
	out.Result = res
	finish := func() int {
		if !out.OK {
			what := " (nothing was uploaded)"
			if *cardID != "" {
				what = " (nothing was copied)"
			}
			out.Errors[len(out.Errors)-1].Message += what
		}
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printPreview(w, res) })
	}
	fail := func(ps ...problem) int {
		for _, p := range ps {
			out.fail(exitFailed, p)
		}
		return finish()
	}

	m, p := loadManifest(dir)
	if p != nil {
		return fail(*p)
	}
	res.ID, res.Version = m.ID, m.Version
	if p := exampleID(m, "preview"); p != nil {
		return fail(*p)
	}
	if *cardID != "" {
		// 先认一遍再跑测试：卡不对时不用等几分钟才知道。
		c, p := findCard(*cardID, m)
		if p == nil && !*replace {
			p = c.published(m.ID)
		}
		// 版本要比卡上那份新：一样的话，联网的掌机会把没签名的这份换成账号里签过名的旧内容，看起来像改了没生效。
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

	// 先问 id 能不能用：不用跑几分钟测试才知道。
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
		Cannot    []cannotPlay `json:"cannot_play"`
	}
	st, p = form.post(c, "/api/device/previews", &r, &r.uploadError, stderr)
	if p != nil {
		return fail(*p)
	}
	// 断在收响应的时候：上一次其实传上去了，再传时服务说这一版已经有了。
	already := st == 409 && r.Error == "old_version" && r.Latest == m.Version
	if st/100 != 2 && !already {
		return fail(uploadProblem(c, m, "preview", st, &r.uploadError)...)
	}
	res.Uploaded, res.Size = true, r.Size
	res.Handhelds = append(res.Handhelds, r.Handhelds...)
	res.Cannot = append(res.Cannot, r.Cannot...)
	return finish()
}

// exampleID 拦下 com.example.（gw new 默认的）和 org.example.（说明里举例的）：id 第一次上传时归这个账号，两个人用同一个会撞上。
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

// raiseVersion 让 game.json 的版本比服务上或卡上的 latest 新：没改版本号的替作者加一个修订号，改游戏的人不用记着它。
// 改了时返回原来的版本。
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

// testAndPack 跑测试、打包，都通过才返回 true；passed 是通过的测试数。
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

// uploadForm 是要上传的 multipart 正文，中途的错误留到 post 时报。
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

// data 和 file 一样，内容是现成的。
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

// post 上传，网断了再试两次；result 是返回的内容，e 是它里面的错误，每次重试前清掉。
func (f *uploadForm) post(c *siteClient, path string, result any, e *uploadError, stderr io.Writer) (int, *problem) {
	if err := f.w.Close(); err != nil && f.err == nil {
		f.err = err
	}
	if f.err != nil {
		return 0, &problem{Code: "internal.io", Message: f.err.Error()}
	}
	fmt.Fprintf(stderr, "uploading %.1f MB...\n", float64(f.buf.Len())/1e6)
	c.http.Timeout = 20 * time.Minute // 慢的上行每秒几十 KB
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
	if c := r.Card; c != nil && c.Copied {
		fmt.Fprintf(w, "%s %s is on the card (%s).\n", r.ID, r.Version, c.File)
		if c.Ejected {
			fmt.Fprintln(w, "The card is ejected: take it out, put it back into the handheld and turn it on.")
		} else {
			fmt.Fprintln(w, "Eject the card on this computer first, then take it out, put it back into the handheld and turn it on.")
		}
		if c.System != "Game & Watch" {
			fmt.Fprintln(w, "The first time it opens, the handheld says it has no platform signature and asks whether to run it: press A.")
		}
	}
	if !r.Uploaded {
		return
	}
	fmt.Fprintf(w, "%s %s is uploaded as a preview: only you can see it.\n", r.ID, r.Version)
	if len(r.Handhelds) > 0 {
		fmt.Fprintf(w, "%s: it shows up under My games within seconds when the handheld is on and online.\n", strings.Join(r.Handhelds, ", "))
	} else if len(r.Cannot) == 0 {
		fmt.Fprintln(w, "No handheld of this account can receive it yet: open gwgo on the handheld, scan its code with a phone and sign in to the same account.")
	}
	for _, c := range r.Cannot {
		fmt.Fprintf(w, "%s will not get it: %s.\n", c.Name, c.explain())
	}
	if r.GnW {
		fmt.Fprintf(w, "Game & Watch: put its card into this computer and run 'gw cards', or download the G&W version at %s.\n", r.Page)
	}
}
