package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
)

// netplay is "netplay" in game.json: the online modes (see docs/netplay.md for the rules). gw pack writes it as
// the online section of the game package (gwp_netplay in gwp.h), and the match command of gw test starts
// matches from it.
type netplay struct {
	Modes []netMode `json:"modes"`
}

type netMode struct {
	ID        string            `json:"id"`
	Name      map[string]string `json:"name"`       // "en" and "zh"
	Teams     int               `json:"teams"`      // number of teams, 1–4 (co-op is 1 team)
	TeamSize  []int             `json:"team_size"`  // least and most seats per team
	MinHumans int               `json:"min_humans"` // least number of human players; the CPU fills the rest
}

// Same as in sdk/include/gw/gwp.h and gw_api.h.
const (
	netModesMax    = 4
	netTeamsMax    = 4
	maxSeats       = 8
	netNameBytes   = 32
	netNameChars   = 10
	gwpNetModeSize = 84
)

func (n *netplay) check() string {
	if len(n.Modes) == 0 || len(n.Modes) > netModesMax {
		return fmt.Sprintf("netplay.modes: declare 1 to %d modes (fewer queues fill faster)", netModesMax)
	}
	seen := map[string]bool{}
	for i, m := range n.Modes {
		at := fmt.Sprintf("netplay.modes[%d]", i)
		if !recordID.MatchString(m.ID) {
			return at + ".id: lowercase letters, digits and -, at most 15 characters"
		}
		if seen[m.ID] {
			return fmt.Sprintf("%s.id: %q is used twice", at, m.ID)
		}
		seen[m.ID] = true
		if e := checkText(at+".name", m.Name, netNameChars, true); e != "" {
			return e
		}
		for _, l := range textLangs {
			if len(m.Name[l]) >= netNameBytes {
				return fmt.Sprintf("%s.name.%s: at most %d bytes of UTF-8", at, l, netNameBytes-1)
			}
		}
		if m.Teams < 1 || m.Teams > netTeamsMax {
			return fmt.Sprintf("%s.teams: 1 to %d (co-op is 1 team)", at, netTeamsMax)
		}
		if len(m.TeamSize) != 2 || m.TeamSize[0] < 1 || m.TeamSize[1] < m.TeamSize[0] {
			return at + ".team_size: [least, most] seats per team, for example [1, 1] or [2, 4]"
		}
		if m.Teams*m.TeamSize[1] > maxSeats {
			return fmt.Sprintf("%s: teams × team_size[1] is %d, at most %d seats", at, m.Teams*m.TeamSize[1], maxSeats)
		}
		if m.Teams*m.TeamSize[0] < 2 {
			return at + ": a mode needs at least 2 seats"
		}
		if m.MinHumans < 1 || m.MinHumans > m.Teams*m.TeamSize[1] {
			return fmt.Sprintf("%s.min_humans: 1 to %d", at, m.Teams*m.TeamSize[1])
		}
	}
	return ""
}

// bytes is the online section: gwp_netplay plus one gwp_net_mode for each mode.
func (n *netplay) bytes() []byte {
	var b bytes.Buffer
	_ = binary.Write(&b, binary.LittleEndian, uint32(len(n.Modes)))
	for _, m := range n.Modes {
		rec := make([]byte, gwpNetModeSize)
		copy(rec[0:recordIDLen-1], m.ID)
		rec[16], rec[17], rec[18], rec[19] = byte(m.Teams), byte(m.TeamSize[0]), byte(m.TeamSize[1]), byte(m.MinHumans)
		for i, l := range textLangs {
			copy(rec[20+i*netNameBytes:20+(i+1)*netNameBytes-1], m.Name[l])
		}
		b.Write(rec)
	}
	return b.Bytes()
}

// mode finds a mode by id and returns its index.
func (n *netplay) mode(id string) (int, *netMode) {
	if n == nil {
		return -1, nil
	}
	for i := range n.Modes {
		if n.Modes[i].ID == id {
			return i, &n.Modes[i]
		}
	}
	return -1, nil
}

// seatsFit checks whether this many seats can be split into teams for this mode: teams of equal size, within
// team_size.
func (m *netMode) seatsFit(seats int) (perTeam int, ok bool) {
	if seats%m.Teams != 0 {
		return 0, false
	}
	perTeam = seats / m.Teams
	return perTeam, perTeam >= m.TeamSize[0] && perTeam <= m.TeamSize[1]
}

// matchBytes returns the bytes of gw_match (--match of the Host Runtime). Teams take consecutive seats: the
// first perTeam seats are team 0.
func matchBytes(mode, seats, perTeam, me int, cpu []bool, data [][]byte) []byte {
	b := make([]byte, 344)
	binary.LittleEndian.PutUint32(b, 344)
	b[4], b[5], b[6], b[7] = byte(mode), byte(seats), byte(me), 0
	for s := 0; s < maxSeats; s++ {
		if s < seats {
			b[8+s] = byte(s / perTeam)
		}
		if s >= seats || cpu[s] {
			b[16+s] = 1 // GW_SEAT_CPU
		}
		if s < seats && data[s] != nil {
			copy(b[24+s*16:24+(s+1)*16], data[s])
		}
		if s < seats && !cpu[s] {
			copy(b[152+s*24:152+(s+1)*24-1], fmt.Sprintf("Player %d", s+1))
		}
	}
	return b
}
