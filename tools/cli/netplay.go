package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
)

// netplay 是 game.json 的 "netplay"：联网模式（规则见 docs/netplay.md 的“游戏的声明”）。
// gw pack 把它写成游戏包的联网段（gwp.h 的 gwp_netplay）；gw test 的 match 命令按它开对局。
type netplay struct {
	Modes []netMode `json:"modes"`
}

type netMode struct {
	ID        string            `json:"id"`
	Name      map[string]string `json:"name"`       // "en"、"zh"
	Teams     int               `json:"teams"`      // 几个队，1–4（合作就是 1 个队）
	TeamSize  []int             `json:"team_size"`  // 每队最少、最多几个席位
	MinHumans int               `json:"min_humans"` // 至少几个真人，其余由 CPU 补
}

// 与 sdk/include/gw/gwp.h、gw_api.h 一致。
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

// bytes 是联网段：gwp_netplay 加每个模式一个 gwp_net_mode。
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

// mode 按 id 找模式，返回下标。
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

// seatsFit 检查 seats 个席位能不能按这个模式分队：每队一样多，在 team_size 之内。
func (m *netMode) seatsFit(seats int) (perTeam int, ok bool) {
	if seats%m.Teams != 0 {
		return 0, false
	}
	perTeam = seats / m.Teams
	return perTeam, perTeam >= m.TeamSize[0] && perTeam <= m.TeamSize[1]
}

// matchBytes 是 gw_match 的字节（Host Runtime 的 --match）。队伍按席位顺序连着分：前 perTeam 个是 0 队。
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
