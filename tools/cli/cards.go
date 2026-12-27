package main

// gw cards finds the cards plugged into this computer and tells which handheld and system each belongs to and
// where games go (docs/creators.md). It only reads and never writes a card. Games are copied by gw preview
// --card (cards_copy.go), which accepts only the ids listed here.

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

// volume is a card plugged into the computer (a FAT or exFAT partition).
type volume struct {
	Path   string // location on this computer, for example /Volumes/SHARE or E:\
	Label  string
	Serial string // serial number of the volume, empty if unavailable
	Size   uint64
	Free   uint64
	files  volumeFiles
}

// volumeFiles reads and writes files on the card. Paths are separated by /, start at the top of the card and
// are not case-sensitive.
type volumeFiles interface {
	// has reports whether the file or directory exists.
	has(path string) bool
	// read reads a file. It returns nil if the file is missing or cannot be read.
	read(path string) []byte
	// put writes data to path (creating directories as needed): it writes a temporary file, reads it back to
	// verify it, and then replaces path with it.
	put(path string, data []byte) error
	// eject finishes writing and ejects the card. It reports whether the card can be taken out.
	eject() bool
}

// listVolumes lists the cards that are plugged in. Tests replace it.
var listVolumes = systemVolumes

// handheldFile is /system/handheld.json, which a handheld writes to its own storage card (see
// docs/game-package.md for the format).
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

// card is one card listed by gw cards.
type card struct {
	ID       string   `json:"id"` // the id for gw preview --card, empty if the card was not recognized
	Volume   string   `json:"volume"`
	Path     string   `json:"path"`
	Handheld string   `json:"handheld"` // name of the handheld, empty if unknown
	System   string   `json:"system"`   // "gwgo", "Knulli", "muOS", "ROCKNIX" or "Game & Watch", empty if unknown
	Source   string   `json:"source"`   // "handheld": written by the handheld itself; "files": inferred from the files on the card
	Gwgo     string   `json:"gwgo"`     // version of gwgo on the handheld, empty if unknown
	ABI      string   `json:"abi"`
	Games    string   `json:"games"`   // the directory on the card where games go
	Package  string   `json:"package"` // "universal" or "gnw-zelda" (the G&W version)
	FreeMB   int      `json:"free_mb"`
	Ready    bool     `json:"ready"`   // can be copied to
	Problem  *problem `json:"problem"` // why it cannot be copied to, and what to do

	root string
	info *handheldFile
	vol  volume
}

// cardRoot is one place on a card where the storage root of a handheld can be: games are in its games/, and the
// files written by the handheld are in its system/.
type cardRoot struct {
	root, system string
	old          []string // older cards without handheld.json: it is this one if all of these exist
	without      string   // and this one does not
}

var cardRoots = []cardRoot{
	{"", "gwgo", []string{"System/current"}, ""},
	{"", "Game & Watch", []string{"system/logs/gwgo.log"}, "System/current"},
	{"saves/abxys/gwgo", "Knulli", []string{"system/abxys/gwgo_libretro.so", "saves/abxys/gwgo/system"}, ""},
	{"MUOS/save/file/gwgo/gwgo", "muOS", []string{"ROMS/ABXYS/GWGO.abxys", "MUOS/save/file/gwgo/gwgo/system"}, ""},
}

const (
	handheldPath  = "system/handheld.json"
	developerPath = "system/store/developer" // developer device: unsigned packages run directly (Developer mode in docs/launcher.md)
	installFix    = "ask the player to put ABXYS on the handheld first: abxys.com/i shows how, step by step"
	openOnceFix   = "ask the player to put the card back, open ABXYS on the handheld once, turn it off and bring the card back"
	networkFix    = "send the game over the network instead: 'gw login' once, then 'gw preview'"
)

// cardProbes returns all files and directories needed to recognize a card (on Windows they are queried in one
// go).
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

// readHandheld reads the file written by the handheld. A missing or damaged file (the power went out while
// writing) counts as none.
func readHandheld(v volume, root string) *handheldFile {
	var h handheldFile
	data := v.files.read(joinCard(root, handheldPath))
	if len(data) == 0 || json.Unmarshal(data, &h) != nil || h.Format != 1 || h.Model == "" || len(h.Profiles) == 0 {
		return nil
	}
	return &h
}

// identify recognizes which handheld the card v belongs to. The file written by the handheld comes first;
// without it, the files on the card decide. A card that matches two kinds is not recognized.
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
		default: // the file of the handheld was copied to some other place
			continue
		}
		if p, err := loadPlatform(h.Model); err == nil && c.Handheld == "" {
			c.Handheld = p.Name
		}
		add(c)
	}
	for _, r := range cardRoots {
		if written[r.root] {
			// The handheld file says G&W, but the gwgo system is installed on the card: list both, which counts
			// as ambiguous below.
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

// whyUnknown explains why a card was not recognized: it has a system we support but ABXYS is not installed or
// was never opened, or it is completely unknown.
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

// blocked explains why m (nil if there is no project) cannot be copied to this card.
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
	// A handheld that can go online runs copied games only in the sandbox, and only one with a sandbox says
	// that it accepts them. A developer device (with developer on the card) runs them directly.
	if !gnw && (c.info == nil || !c.info.CardGames) && !c.vol.files.has(joinCard(c.root, developerPath)) {
		return &problem{Code: "cards.not_accepted", Message: "this handheld does not run games copied to its card yet", Fix: networkFix}
	}
	return nil
}

// findCards lists the cards that are plugged in. m is the game to copy (nil if there is none).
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
	// Cards that can be copied to come first; unrecognized ones (probably other USB drives) come last.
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

// describe is a phrase for the player: which handheld and which system.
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
	Project string `json:"project"` // the project that was checked for whether it can run, empty if there is none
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
	// When run in a project, also tell whether this game can run on the handheld of each card. Outside a
	// project, only recognize the cards.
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
