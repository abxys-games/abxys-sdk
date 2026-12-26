package main

// gw preview --card：把游戏拷进 gw cards 认出、玩家确认过的那张卡（docs/creators.md 的“拷进卡”）。

import (
	"fmt"
	"os"
	"slices"

	"github.com/abxys-games/abxys-sdk/tools/packager"
)

// cardCopy 是拷卡的结果。
type cardCopy struct {
	ID       string `json:"id"`
	Handheld string `json:"handheld"`
	System   string `json:"system"`
	File     string `json:"file"`    // 卡上的文件
	Copied   bool   `json:"copied"`  // 写好并核对过了
	Ejected  bool   `json:"ejected"` // 已经弹出，可以拔卡
}

// cardPackageName 是游戏包在卡上 games/ 里的文件名：<游戏 id>.gwp，和商店下载的同名。
// 同一个游戏在卡上只留一份，否则设备按 id 找游戏（重放）时可能找到另一份旧的。
func cardPackageName(id string) string {
	return id + ".gwp"
}

// findCard 重新认一遍插着的卡，找出编号是 id 的那张；换了卡、认出来的不一样了，编号就对不上。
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

// published 说明卡上已经有从 ABXYS 下载的这款游戏：玩家同意了才换掉。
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

// version 是卡上这款游戏的版本，没有时是空的。
func (c *card) version(id string) string {
	h, _, err := packager.Read(c.vol.files.read(c.Games + "/" + cardPackageName(id)))
	if err != nil {
		return ""
	}
	return fmt.Sprintf("%d.%d.%d", h.Version[0], h.Version[1], h.Version[2])
}

// copyToCard 把 pack 打好的包拷进编号是 id 的卡。
func copyToCard(id string, m *manifest, pack *packResult) (*cardCopy, *problem) {
	c, p := findCard(id, m)
	if p != nil {
		return nil, p
	}
	file := pack.Output
	if c.Package == gnwModel {
		// 兼容 G&W 的现代档游戏另有 G&W 版；经典档的游戏只有一个包，两种掌机都能运行。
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
	// 新的写完才换掉旧的，所以要放得下整个新包，再留 1 MB 给存档。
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
