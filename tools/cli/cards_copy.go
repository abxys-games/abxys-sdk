package main

// gw preview --card copies the game to the card that gw cards recognized and the player confirmed
// (docs/creators.md).

import (
	"fmt"
	"os"
	"slices"

	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// cardCopy is the result of copying to a card.
type cardCopy struct {
	ID       string `json:"id"`
	Handheld string `json:"handheld"`
	System   string `json:"system"`
	File     string `json:"file"`    // the file on the card
	Copied   bool   `json:"copied"`  // written and verified
	Ejected  bool   `json:"ejected"` // ejected, the card can be taken out
}

// cardPackageName is the file name of the game package in games/ on the card: <game id>.gwp, the same as for a
// download from the store.
// A card keeps only one copy of a game. Otherwise the device, which looks up games by id (for replays), might
// find an older copy.
func cardPackageName(id string) string {
	return id + ".gwp"
}

// findCard recognizes the plugged-in cards again and returns the one with this id. If the card was swapped or
// is recognized as something else, the id no longer matches.
func findCard(id string, m *manifest) (*card, *problem) {
	cards, err := findCards(m)
	if err != nil {
		return nil, &problem{Code: "cards.io", Message: err.Error(), Fix: networkFix}
	}
	if len(cards) == 0 {
		return nil, &noCards
	}
	i := slices.IndexFunc(cards, func(c card) bool { return c.ID != "" && c.ID == id })
	if i < 0 {
		return nil, &problem{Code: "cards.changed", Message: "no card with the number " + id + " is plugged in: it was taken out or changed",
			Fix: "run 'gw cards', tell the player which handheld and system it found, and copy only after they agree"}
	}
	return &cards[i], cards[i].Problem
}

// published reports that the card already has this game downloaded from ABXYS. It is replaced only if the
// player agrees.
func (c *card) published(id string) *problem {
	old := c.vol.files.read(c.Games + "/" + cardPackageName(id))
	if old == nil {
		return nil
	}
	official, _, _ := packager.Verify(old, nil)
	if player, _, _ := packager.Verify(old, packager.PlayerKeys); official != packager.SigValid && player != packager.SigValid {
		return nil
	}
	return &problem{Code: "cards.published", Message: "the card already has the published " + id,
		Fix: "ask the player whether to replace it with this version; if so, add --replace"}
}

// version is the version of this game on the card, or empty if it is not there.
func (c *card) version(id string) string {
	h, _, err := packager.Read(c.vol.files.read(c.Games + "/" + cardPackageName(id)))
	if err != nil {
		return ""
	}
	return fmt.Sprintf("%d.%d.%d", h.Version[0], h.Version[1], h.Version[2])
}

// copyToCard copies the package built in pack to the card with this id.
func copyToCard(id string, m *manifest, pack *packResult) (*cardCopy, *problem) {
	c, p := findCard(id, m)
	if p != nil {
		return nil, p
	}
	file := pack.Output
	if c.Package == gnwModel {
		// A modern game compatible with G&W also has a G&W version. A classic game has a single package that
		// runs on both kinds of handheld.
		for _, v := range pack.Devices {
			if v.Device == gnwModel {
				file = v.Output
			}
		}
	}
	data, err := os.ReadFile(file)
	if err != nil {
		return nil, &problem{Code: "internal.io", Message: err.Error()}
	}
	res := &cardCopy{ID: c.ID, Handheld: c.Handheld, System: c.System, File: c.Games + "/" + cardPackageName(m.ID)}
	// The old file is replaced only after the new one is written, so there must be room for the whole new
	// package, plus 1 MB for save data.
	if need := uint64(len(data)) + 1<<20; c.vol.Free < need {
		return res, &problem{Code: "cards.full", Message: fmt.Sprintf("the card has %.1f MB free, the game needs %.1f MB", float64(c.vol.Free)/1e6, float64(need)/1e6),
			Fix: "ask the player to delete something from the card"}
	}
	if err := c.vol.files.put(res.File, data); err != nil {
		return res, &problem{Code: "cards.write", Message: "cannot write to the card: " + err.Error(),
			Fix: "check that the card is still in and its lock switch is off, then run 'gw cards' again"}
	}
	res.Copied = true
	res.Ejected = c.vol.files.eject()
	return res, nil
}
