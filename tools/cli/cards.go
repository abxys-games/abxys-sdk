package main

// gw cards：找出插在这台电脑上的卡，认出是哪台掌机、什么系统，游戏该放在哪里（docs/creators.md 的“拷进卡”）。
// 只读，不写卡；拷游戏是 gw preview --card（cards_copy.go），只收这里列出的编号。

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strings"
)

// volume 是插在电脑上的一张卡（FAT 或 exFAT 的一个分区）。
type volume struct {
	Path   string // 在这台电脑上的位置，例如 /Volumes/SHARE、E:\
	Label  string
	Serial string // 卷的序列号，拿不到时是空
	Size   uint64
	Free   uint64
	files  volumeFiles
}

// volumeFiles 读写卡上的文件，路径用 / 分隔、从卡的最外层算起，不分大小写。
type volumeFiles interface {
	// has 说明有没有这个文件或目录。
	has(path string) bool
	// read 读一个文件，没有或读不了时返回 nil。
	read(path string) []byte
	// put 把 data 写成 path（需要时建目录）：先写临时文件，读回来核对了再换上去。
	put(path string, data []byte) error
	// eject 写完并弹出，返回可以拔卡了。
	eject() bool
}

// listVolumes 列出插着的卡，测试时换掉。
var listVolumes = systemVolumes

// handheldFile 是掌机写在自己存储卡上的 /system/handheld.json（格式见 docs/game-package.md）。
type handheldFile struct {
	Format        int      `json:"format"`
	Model         string   `json:"model"`
	Player        string   `json:"player"`
	PlayerVersion string   `json:"player_version"`
	ABI           string   `json:"abi"`
	Profiles      []string `json:"profiles"`
	Screen        []int    `json:"screen"`
	Buttons       []string `json:"buttons"`
	Handheld      string   `json:"handheld"`
	Host          string   `json:"host"`
	HostVersion   string   `json:"host_version"`
	CardGames     bool     `json:"card_games"`
}

// card 是 gw cards 列出的一张卡。
type card struct {
	ID       string   `json:"id"` // gw preview --card 用的编号；没认出来时是空
	Volume   string   `json:"volume"`
	Path     string   `json:"path"`
	Handheld string   `json:"handheld"` // 掌机的名字，不知道时是空
	System   string   `json:"system"`   // "gwgo"、"Knulli"、"muOS"、"ROCKNIX"、"Game & Watch"，不知道时是空
	Source   string   `json:"source"`   // "handheld"：掌机自己写的；"files"：按卡上的文件推断的
	Gwgo     string   `json:"gwgo"`     // 掌机上 gwgo 的版本，不知道时是空
	ABI      string   `json:"abi"`
	Games    string   `json:"games"`   // 游戏放在卡上的哪个目录
	Package  string   `json:"package"` // "universal" 或 "gnw-zelda"（G&W 版）
	FreeMB   int      `json:"free_mb"`
	Ready    bool     `json:"ready"`   // 能拷
	Problem  *problem `json:"problem"` // 不能拷的原因和怎么办

	root string
	info *handheldFile
	vol  volume
}

// cardRoot 是掌机的存储卡根目录在卡上的一种位置：游戏在它的 games/，掌机写的文件在它的 system/。
type cardRoot struct {
	root, system string
	old          []string // 还没有 handheld.json 的老卡：这些都在就是它
	without      string   // 而且没有这个
}

var cardRoots = []cardRoot{
	{"", "gwgo", []string{"System/current"}, ""},
	{"", "Game & Watch", []string{"system/logs/gwgo.log"}, "System/current"},
	{"saves/abxys/gwgo", "Knulli", []string{"system/abxys/gwgo_libretro.so", "saves/abxys/gwgo/system"}, ""},
	{"MUOS/save/file/gwgo/gwgo", "muOS", []string{"ROMS/ABXYS/GWGO.abxys", "MUOS/save/file/gwgo/gwgo/system"}, ""},
}

const (
	handheldPath  = "system/handheld.json"
	developerPath = "system/store/developer" // 开发机：没签名的包能直接运行（docs/launcher.md 的 Developer mode）
	installFix    = "ask the player to put ABXYS on the handheld first: abxys.com/i shows how, step by step"
	openOnceFix   = "ask the player to put the card back, open ABXYS on the handheld once, turn it off and bring the card back"
	networkFix    = "send the game over the network instead: 'gw login' once, then 'gw preview'"
)

// cardProbes 是认卡要看的全部文件和目录（Windows 上一次问完）。
func cardProbes() []string {
	out := []string{"system/knulli.conf", "system/abxys/gwgo_libretro.so", "MUOS"}
	for _, r := range cardRoots {
		out = append(out, joinCard(r.root, handheldPath), joinCard(r.root, developerPath))
		out = append(out, r.old...)
	}
	slices.Sort(out)
	return slices.Compact(out)
}

func joinCard(root, path string) string {
	if root == "" {
		return path
	}
	return root + "/" + path
}

// readHandheld 读掌机写的文件；没有、写坏了（写到一半没电了）都当作没有。
func readHandheld(v volume, root string) *handheldFile {
	var h handheldFile
	data := v.files.read(joinCard(root, handheldPath))
	if len(data) == 0 || json.Unmarshal(data, &h) != nil || h.Format != 1 || h.Model == "" || len(h.Profiles) == 0 {
		return nil
	}
	return &h
}

// identify 认出 v 是哪台掌机的卡。掌机自己写的文件优先；没有时按卡上的文件推断；对得上两种的不认。
func identify(v volume) card {
	var found []card
	written := map[string]bool{}
	add := func(c card) {
		c.Games = joinCard(c.root, "games")
		c.vol = v
		found = append(found, c)
	}
	for _, r := range cardRoots {
		if written[r.root] {
			continue
		}
		h := readHandheld(v, r.root)
		if h == nil {
			continue
		}
		written[r.root] = true
		c := card{Source: "handheld", root: r.root, info: h, Gwgo: h.PlayerVersion, ABI: h.ABI, Handheld: h.Handheld, Package: "universal"}
		switch {
		case r.root != "" && h.Player == "libretro":
			c.System = r.system
		case r.root == "" && h.Model == gnwModel:
			c.System, c.Package = "Game & Watch", gnwModel
		case r.root == "" && h.Player == "gwgo":
			c.System = "gwgo"
		default: // 掌机的文件被拷到了别的地方
			continue
		}
		if p, err := loadPlatform(h.Model); err == nil && c.Handheld == "" {
			c.Handheld = p.Name
		}
		add(c)
	}
	for _, r := range cardRoots {
		if written[r.root] {
			// 掌机写的说是 G&W，卡上却装着 gwgo 系统：两种都列上，下面当作认不准。
			if r.system == "gwgo" && len(found) > 0 && found[0].System == "Game & Watch" && r.matches(v) {
				add(card{System: r.system, root: r.root})
			}
			continue
		}
		if !r.matches(v) {
			continue
		}
		c := card{Source: "files", root: r.root, System: r.system, Package: "universal"}
		if r.system == "Game & Watch" {
			c.Package, c.Handheld = gnwModel, r.system
		}
		add(c)
	}
	c := card{vol: v}
	switch len(found) {
	case 0:
		c.System, c.Problem = whyUnknown(v)
	case 1:
		c = found[0]
		sum := sha256.Sum256([]byte(strings.Join([]string{v.Serial, v.Label, fmt.Sprint(v.Size), c.root, c.System, c.Handheld}, "\x00")))
		c.ID = hex.EncodeToString(sum[:3])
	default:
		c.Problem = &problem{Code: "cards.ambiguous", Message: "the card looks like it belongs to two handhelds: " + found[0].System + " and " + found[1].System,
			Fix: "do not copy: " + networkFix}
	}
	c.Volume, c.Path, c.FreeMB = v.Label, v.Path, int(v.Free>>20)
	return c
}

func (r *cardRoot) matches(v volume) bool {
	return !slices.ContainsFunc(r.old, func(p string) bool { return !v.files.has(p) }) && (r.without == "" || !v.files.has(r.without))
}

// whyUnknown 说明为什么认不出来：装着我们支持的系统但还没有 ABXYS、没打开过，或者完全不认识。
func whyUnknown(v volume) (system string, p *problem) {
	switch {
	case strings.EqualFold(v.Label, "ROCKNIX"):
		return "ROCKNIX", &problem{Code: "cards.not_visible", Message: "ROCKNIX keeps its games on a partition computers cannot read", Fix: networkFix}
	case v.files.has("system/knulli.conf") || v.files.has("system/abxys/gwgo_libretro.so"):
		if v.files.has("system/abxys/gwgo_libretro.so") {
			return "Knulli", &problem{Code: "cards.never_opened", Message: "ABXYS is on this card but has not been opened yet", Fix: openOnceFix}
		}
		return "Knulli", &problem{Code: "cards.no_abxys", Message: "this card has Knulli but not ABXYS", Fix: installFix}
	case v.files.has("MUOS"):
		if v.files.has("ROMS/ABXYS/GWGO.abxys") {
			return "muOS", &problem{Code: "cards.never_opened", Message: "ABXYS is on this card but has not been opened yet", Fix: openOnceFix}
		}
		return "muOS", &problem{Code: "cards.no_abxys", Message: "this card has muOS but not ABXYS", Fix: installFix}
	}
	return "", &problem{Code: "cards.unknown", Message: "this is not the card of a handheld with ABXYS, or ABXYS has never been opened on it",
		Fix: "do not copy anything to it; if it is the handheld's card, " + openOnceFix}
}

// blocked 说明为什么不能把 m（没有项目时是 nil）拷进这张卡。
func (c *card) blocked(m *manifest) *problem {
	if c.Problem != nil {
		return c.Problem
	}
	gnw := c.Package == gnwModel
	if m != nil {
		switch {
		case gnw && !slices.Contains(m.Targets, "armv7em-dp"):
			return &problem{Code: "cards.no_gnw", Message: m.ID + " has no Game & Watch version",
				Fix: "read guide/gnw.md; tell the player this game does not run on a Game & Watch unless a version for it is made"}
		case !gnw && !slices.Contains(m.Targets, "aarch64"):
			return &problem{Code: "cards.no_code", Message: m.ID + " is only built for the Game & Watch", Fix: "add \"aarch64\" to \"targets\" in game.json"}
		}
	}
	if c.info != nil {
		var major, minor int
		fmt.Sscanf(c.info.ABI, "%d.%d", &major, &minor)
		if major != abiMajor || minor < abiMinor {
			return &problem{Code: "cards.old_system", Message: fmt.Sprintf("ABXYS on this handheld (%s) is older than this game needs", c.Gwgo),
				Fix: "ask the player to update ABXYS on the handheld (Settings, System, System update; for a Game & Watch abxys.com/i), then try again"}
		}
		if m != nil && len(c.info.Buttons) > 0 {
			for _, b := range m.Buttons {
				if names, ok := map[string][]string{"dpad": {"up", "down", "left", "right"}}[b]; ok {
					if !slices.ContainsFunc(names, func(n string) bool { return !slices.Contains(c.info.Buttons, n) }) {
						continue
					}
				} else if slices.Contains(c.info.Buttons, b) {
					continue
				}
				return &problem{Code: "cards.no_button", Message: fmt.Sprintf("the game needs the button %q, which this handheld does not have", b),
					Fix: "make the game playable without it and remove it from \"buttons\" in game.json"}
			}
		}
	}
	// 联网的掌机只在沙箱里运行拷进来的游戏，有沙箱的才写着接受；开发机（卡上有 developer）直接运行。
	if !gnw && (c.info == nil || !c.info.CardGames) && !c.vol.files.has(joinCard(c.root, developerPath)) {
		return &problem{Code: "cards.not_accepted", Message: "this handheld does not run games copied to its card yet", Fix: networkFix}
	}
	return nil
}

// findCards 列出插着的卡，m 是要拷的游戏（没有时是 nil）。
func findCards(m *manifest) ([]card, error) {
	vols, err := listVolumes()
	if err != nil {
		return nil, err
	}
	cards := []card{}
	for _, v := range vols {
		c := identify(v)
		c.Problem = c.blocked(m)
		c.Ready = c.Problem == nil
		cards = append(cards, c)
	}
	// 能拷的排前面，认不出的（多半是别的 U 盘）排最后。
	slices.SortStableFunc(cards, func(a, b card) int { return cardRank(a) - cardRank(b) })
	return cards, nil
}

func cardRank(c card) int {
	switch {
	case c.Ready:
		return 0
	case c.ID != "":
		return 1
	case c.System != "":
		return 2
	}
	return 3
}

// describe 是说给玩家听的一句：哪台掌机、什么系统。
func (c *card) describe() string {
	switch {
	case c.System == "Game & Watch" || c.System == "":
		return firstNonEmpty(c.Handheld, "unknown card")
	case c.Handheld == "":
		return "a handheld with " + c.System
	}
	return c.Handheld + " with " + c.System
}

func firstNonEmpty(s ...string) string {
	for _, x := range s {
		if x != "" {
			return x
		}
	}
	return ""
}

type cardsResult struct {
	Project string `json:"project"` // 核对了哪个项目能不能玩，没有项目时是空
	Cards   []card `json:"cards"`
}

var noCards = problem{Code: "cards.none", Message: "no handheld card is plugged into this computer",
	Fix: "ask the player to turn the handheld off, take its card out and put it into this computer (a card reader is fine), then run 'gw cards' again; " +
		"a handheld that can go online needs no card: 'gw login', then 'gw preview'"}

func cmdCards(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("cards")
	pos, code, done := parseArgs(fs, "cards", args, 1, stdout, stderr)
	if done {
		return code
	}
	out := newOutput("cards")
	res := &cardsResult{Cards: []card{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) { printCards(w, res) })
	}
	// 在项目里运行时顺便说这款游戏在每张卡的掌机上能不能玩；不在项目里只认卡。
	dir := "."
	if len(pos) == 1 {
		dir = pos[0]
	}
	var m *manifest
	if _, err := os.Stat(filepath.Join(dir, "game.json")); err == nil || len(pos) == 1 {
		var p *problem
		if m, p = loadManifest(dir); p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		res.Project = dir
	}
	cards, err := findCards(m)
	if err != nil {
		out.fail(exitFailed, problem{Code: "cards.io", Message: err.Error(), Fix: networkFix})
		return finish()
	}
	res.Cards = cards
	if len(cards) == 0 {
		out.fail(exitFailed, noCards)
	}
	return finish()
}

func printCards(w io.Writer, res *cardsResult) {
	for _, c := range res.Cards {
		where := c.Path
		if c.Volume != "" {
			where = c.Volume + ", " + c.Path
		}
		fmt.Fprintf(w, "%-7s %s (%s)\n", firstNonEmpty(c.ID, "-"), c.describe(), where)
		if c.Source == "files" {
			fmt.Fprintln(w, "        worked out from the files on the card: ask the player whether it is right")
		}
		if c.Ready {
			fmt.Fprintf(w, "        ask the player whether to copy the game to this card, then: gw preview --card %s\n", c.ID)
		} else {
			fmt.Fprintf(w, "        cannot copy: %s\n        %s\n", c.Problem.Message, c.Problem.Fix)
		}
	}
}
