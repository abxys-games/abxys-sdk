package main

// gw publish：把一版游戏交给 ABXYS 审核（docs/creators.md 的“发布”，接口见 docs/creator-api.md）。跑测试、打包，录演示视频，
// 取封面、截图和主视觉，连同 store.json 里的商店资料一起上传。上传的只是草稿：玩家本人在给出的网址上看过、点了“提交审核”才算提交。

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
	Previous    string       `json:"previous_version,omitempty"` // game.json 原来的版本：不比上架的新，gw 往上加了一个修订号
	Tests       int          `json:"tests"`                      // 通过的测试
	Uploaded    bool         `json:"uploaded"`
	URL         string       `json:"url"`         // 玩家看草稿、点“提交审核”的网址
	GnW         bool         `json:"gnw"`         // 带了 G&W 版
	Source      bool         `json:"source"`      // 附了源码：别的玩家可以改编它
	Media       string       `json:"media"`       // 演示视频、截图和主视觉在哪个目录：交给玩家之前先看一遍
	Published   string       `json:"published"`   // 上架的最新一版，没有时是空的
	Submissions []submission `json:"submissions"` // --status：交过的，新的在前
}

// submission 是交过的一份。
type submission struct {
	Number      int     `json:"number"`
	Version     string  `json:"version"`
	State       string  `json:"state"` // draft、pending、approved、rejected、withdrawn
	URL         string  `json:"url"`
	SubmittedAt *string `json:"submitted_at"`
	DecidedAt   *string `json:"decided_at"`
	Reasons     []struct {
		Code string `json:"code"`
		En   string `json:"en"`
		Zh   string `json:"zh"`
	} `json:"reasons"`
	Note *string `json:"note"` // 审核员写给作者的话
}

// listing 是项目里的 store.json：游戏在 ABXYS 上的资料，不进游戏包。
type listing struct {
	Category  string `json:"category"`
	TaglineEn string `json:"tagline_en"`
	TaglineZh string `json:"tagline_zh"`
	SummaryEn string `json:"summary_en"`
	SummaryZh string `json:"summary_zh"`
	Demo      int    `json:"demo"`  // 演示视频从开机后第几秒录起
	Price     int    `json:"price"` // 标价（积分），0 是免费
	Trial     int    `json:"trial"` // 标了价的能试玩几分钟
	// 改编（docs/abxys.md 的“改编”）：source 是把源码一起交上去、让别的玩家能改编；remix_of 是改编自哪一款的编号（gw remix 写的），
	// changes 是改了哪几方面。改编版一定附源码。
	Source  bool     `json:"source"`
	RemixOf int      `json:"remix_of"`
	Changes []string `json:"changes"`
}

const (
	listingFile = "store.json"
	demoSeconds = 15  // 演示视频多长
	demoDefault = 12  // 没写 demo 时从哪里录起：演示模式在闲置约 10 秒后开始
	demoLatest  = 600 // demo 最大写多少
	priceMin    = 100 // 标价的范围，积分
	priceMax    = 1000
	trialUsual  = 10 // 没写 trial 时能试玩几分钟
)

// trials 是能选的试玩时长，分钟。
var trials = []int{5, 10, 20}

// categories 是 ABXYS 的分类（abxys 仓库的 worker/src/categories.ts）。
var categories = []string{"action", "adventure", "arcade", "platformer", "puzzle", "racing", "shooter", "sports", "strategy"}

// loadListing 读 store.json 并核对，也查 game.json 里发布要的几样。长度的上限和服务的一样：早点发现，不用等测试跑完。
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
	var out []problem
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
		for _, c := range changeTags { // 按固定的顺序交上去
			if slices.Contains(l.Changes, c) {
				tags = append(tags, c)
			}
		}
		if len(tags) == 0 || len(tags) != len(l.Changes) {
			out = append(out, bad("%s: changes is %q, must list what this remix changes, each once: %s", path, l.Changes, strings.Join(changeTags, ", ")))
		}
		l.Changes = tags
	}
	// 经典档的游戏把 G&W 的代码放在通用的包里，没有单独的 G&W 版可以不传。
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
		if !out.OK && !*status {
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

	m, p := loadManifest(dir)
	if p != nil {
		return fail(*p)
	}
	res.ID, res.Version = m.ID, m.Version
	if p := exampleID(m, "publish"); p != nil {
		return fail(*p)
	}
	var l *listing
	if !*status {
		var ps []problem
		if l, ps = loadListing(dir, m); len(ps) > 0 {
			return fail(ps...)
		}
	}
	// 附的源码先打好：项目里有打不进包的东西，不用等测试和录像跑完才知道。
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
	// 经典档的游戏把 G&W 的代码放在通用的包里，没有单独的 G&W 版可以不传。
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
	var r struct {
		uploadError
		submission
	}
	st, p = form.post(c, "/api/device/submissions", &r, &r.uploadError, stderr)
	if p != nil {
		return fail(*p)
	}
	if st/100 != 2 {
		return fail(uploadProblem(c, m, "publish", st, &r.uploadError)...)
	}
	res.Uploaded, res.URL = true, r.URL
	return finish()
}

// meta 是随包上传的资料。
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

// makeMedia 把演示视频、截图和主视觉做到 to 里，返回截图的文件。规格和官方游戏的一样（abxys 仓库的 tools/publish.sh）。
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
		// 卡片在高密度的屏幕上要清楚：宽不到 1000 的放大一倍。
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

// enlarge 把 PNG 按整数倍放大，像素保持方正。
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

// encodeDemo 编码成 1280×720 的 MP4。画面放大到 720 行（游戏的画面都是 240 行的整数倍，像素大小一致），比例不同时两边留边；
// 放不下时按整数倍放大。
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
	if !r.Uploaded {
		return
	}
	fmt.Fprintf(w, "%s %s is uploaded as a draft. It is not submitted yet.\n", r.ID, r.Version)
	fmt.Fprintf(w, "Ask the player to open %s on their phone, look at the page and tap Submit for review.\n", r.URL)
}

// explain 是一份的状态和接下来做什么。
func (s submission) explain() string {
	switch s.State {
	case "draft":
		return "a draft; the player submits it at " + s.URL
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
