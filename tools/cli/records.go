package main

import (
	"bytes"
	"encoding/binary"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"sync"
	"unicode/utf8"
)

// records 是 game.json 的 "records"：上榜的模式和成就（规则见 docs/records.md，字段见 docs/game-package.md）。
// gw pack 把它写成游戏包的纪录段（gwp.h 的 gwp_records），Host Runtime 用 --records 读同样的字节。
type records struct {
	Modes          []recordMode        `json:"modes"`
	Achievements   []achievement       `json:"achievements"`
	ChallengeLines []map[string]string `json:"challenge_lines"` // 游戏自己加的挑战的话，排在平台的 8 句后面
}

type recordMode struct {
	ID      string            `json:"id"`
	Name    map[string]string `json:"name"`    // "en"、"zh"
	Measure map[string]string `json:"measure"` // 一句“比什么”
	Better  string            `json:"better"`  // "higher" 或 "lower"
	Display string            `json:"display"` // "number"、"time"、"grade"
	Unit    map[string]string `json:"unit"`    // 数字的单位，可以没有
	Grades  []string          `json:"grades"`  // display 是 "grade" 时：段位的名字，从低到高
	Max     int64             `json:"max"`     // 成绩的上限；段位加数字时是数字的上限
	Balance int               `json:"balance"` // 平衡版本，不写是 1
	Daily   bool              `json:"daily"`   // 每日一局：只有今日榜，种子是 gw_record_today()
}

type achievement struct {
	ID          string            `json:"id"`
	Name        map[string]string `json:"name"`
	Description map[string]string `json:"description"` // 怎样解锁
	Hidden      bool              `json:"hidden"`      // 解锁前不显示名字和说明
}

// 与 sdk/include/gw/gwp.h 一致。
const (
	recordModesMax        = 8
	recordAchievementsMax = 64
	recordIDLen           = 16
	recordGradesMax       = 24
	gradeLen              = 8
	gwpModeSize           = 244
	gwpAchievementSize    = 36
	challengeLinesMax     = 4
	gwpLinesSize          = 40         // gwp_lines：魔数、句数、4 句的两种语言
	gwpLinesMagic         = 0x4C435747 // "GWCL"
	gwpModeDaily          = 1          // gwp_mode.flags 的 GWP_MODE_DAILY
)

var (
	recordID     = regexp.MustCompile(`^[a-z0-9][a-z0-9-]{0,14}$`)
	gradeName    = regexp.MustCompile(`^[!-~]{1,7}$`) // 可见的 ASCII，最多 7 个字符
	betterCodes  = map[string]byte{"higher": 0, "lower": 1}
	displayCodes = map[string]byte{"number": 0, "time": 1, "grade": 2}
	textLangs    = []string{"en", "zh"} // 下标是 GW_LANG_*
)

// checkText 检查一组中英文：要有 en 和 zh，不能有别的语言，每种不超过 limit 个字。
func checkText(field string, t map[string]string, limit int, required bool) string {
	if len(t) == 0 && !required {
		return ""
	}
	for k := range t {
		if k != "en" && k != "zh" {
			return fmt.Sprintf("%s: %q is not \"en\" or \"zh\"", field, k)
		}
	}
	for _, l := range textLangs {
		if t[l] == "" {
			return fmt.Sprintf("%s: needs both \"en\" and \"zh\"", field)
		}
		if utf8.RuneCountInString(t[l]) > limit {
			return fmt.Sprintf("%s.%s: at most %d characters", field, l, limit)
		}
	}
	return ""
}

// check 检查声明，返回第一处错误（空字符串表示没问题）。顺带把没写的平衡版本补成 1。
func (r *records) check() string {
	if len(r.Modes) == 0 && len(r.Achievements) == 0 {
		return "records: declare at least one mode or achievement, or leave records out"
	}
	if len(r.Modes) > recordModesMax {
		return fmt.Sprintf("records.modes: at most %d ranked modes", recordModesMax)
	}
	if len(r.Achievements) > recordAchievementsMax {
		return fmt.Sprintf("records.achievements: at most %d", recordAchievementsMax)
	}
	seen := map[string]bool{}
	for i := range r.Modes {
		m := &r.Modes[i]
		at := fmt.Sprintf("records.modes[%d]", i)
		if !recordID.MatchString(m.ID) {
			return at + ".id: lowercase letters, digits and '-', at most 15 characters"
		}
		if seen[m.ID] {
			return fmt.Sprintf("%s.id: %q is used twice", at, m.ID)
		}
		seen[m.ID] = true
		for _, e := range []string{checkText(at+".name", m.Name, 24, true), checkText(at+".measure", m.Measure, 60, true),
			checkText(at+".unit", m.Unit, 8, false)} {
			if e != "" {
				return e
			}
		}
		if _, ok := betterCodes[m.Better]; !ok {
			return at + ".better: must be \"higher\" or \"lower\""
		}
		if _, ok := displayCodes[m.Display]; !ok {
			return at + ".display: must be \"number\", \"time\" or \"grade\""
		}
		if m.Display == "time" && len(m.Unit) > 0 {
			return at + ".unit: a time has no unit"
		}
		if m.Display == "grade" {
			if len(m.Grades) < 2 || len(m.Grades) > recordGradesMax {
				return fmt.Sprintf("%s.grades: 2 to %d grade names, lowest first", at, recordGradesMax)
			}
			names := map[string]bool{}
			for _, g := range m.Grades {
				if !gradeName.MatchString(g) || names[g] {
					return fmt.Sprintf("%s.grades: %q must be 1 to 7 visible ASCII characters and unique", at, g)
				}
				names[g] = true
			}
		} else if len(m.Grades) > 0 {
			return at + ".grades: only for display \"grade\""
		}
		limit := int64(0x7FFFFFFF)
		if m.Display == "grade" {
			limit = 0xFFFF
		}
		if m.Max <= 0 || m.Max > limit {
			return fmt.Sprintf("%s.max: the highest score the mode can reach, 1 to %d", at, limit)
		}
		if m.Balance == 0 {
			m.Balance = 1
		}
		if m.Balance < 1 || m.Balance > 0xFFFF {
			return at + ".balance: 1 to 65535"
		}
	}
	if len(r.ChallengeLines) > challengeLinesMax {
		return fmt.Sprintf("records.challenge_lines: at most %d", challengeLinesMax)
	}
	if len(r.ChallengeLines) > 0 && len(r.Modes) == 0 {
		return "records.challenge_lines: challenges need a mode"
	}
	for i, l := range r.ChallengeLines {
		if e := checkText(fmt.Sprintf("records.challenge_lines[%d]", i), l, 24, true); e != "" {
			return e
		}
	}
	seen = map[string]bool{}
	for i, a := range r.Achievements {
		at := fmt.Sprintf("records.achievements[%d]", i)
		if !recordID.MatchString(a.ID) {
			return at + ".id: lowercase letters, digits and '-', at most 15 characters"
		}
		if seen[a.ID] {
			return fmt.Sprintf("%s.id: %q is used twice", at, a.ID)
		}
		seen[a.ID] = true
		for _, e := range []string{checkText(at+".name", a.Name, 24, true), checkText(at+".description", a.Description, 60, true)} {
			if e != "" {
				return e
			}
		}
	}
	return ""
}

// bytes 是纪录段的内容：文件头、定长的模式和成就、挑战的话，最后是字符串区（偏移相对本段开头）。
func (r *records) bytes() []byte {
	le := binary.LittleEndian
	lines := 8 + len(r.Modes)*gwpModeSize + len(r.Achievements)*gwpAchievementSize
	fixed := lines + gwpLinesSize
	var strs bytes.Buffer
	str := func(s string) uint32 {
		if s == "" {
			return 0
		}
		off := uint32(fixed + strs.Len())
		strs.WriteString(s)
		strs.WriteByte(0)
		return off
	}
	text := func(b []byte, t map[string]string) {
		for i, l := range textLangs {
			le.PutUint32(b[4*i:], str(t[l]))
		}
	}
	out := make([]byte, fixed)
	le.PutUint32(out[0:], uint32(len(r.Modes)))
	le.PutUint32(out[4:], uint32(len(r.Achievements)))
	for i, m := range r.Modes {
		b := out[8+i*gwpModeSize:]
		copy(b[:recordIDLen-1], m.ID)
		b[16] = betterCodes[m.Better]
		b[17] = displayCodes[m.Display]
		le.PutUint16(b[18:], uint16(m.Balance))
		le.PutUint32(b[20:], uint32(m.Max))
		le.PutUint16(b[24:], uint16(len(m.Grades)))
		if m.Daily {
			le.PutUint16(b[26:], gwpModeDaily)
		}
		for k, g := range m.Grades {
			copy(b[28+k*gradeLen:28+k*gradeLen+gradeLen-1], g)
		}
		g := 28 + recordGradesMax*gradeLen
		text(b[g:], m.Name)
		text(b[g+8:], m.Measure)
		text(b[g+16:], m.Unit)
	}
	for i, a := range r.Achievements {
		b := out[8+len(r.Modes)*gwpModeSize+i*gwpAchievementSize:]
		copy(b[:recordIDLen-1], a.ID)
		if a.Hidden {
			le.PutUint32(b[16:], 1)
		}
		text(b[20:], a.Name)
		text(b[28:], a.Description)
	}
	le.PutUint32(out[lines:], gwpLinesMagic)
	le.PutUint32(out[lines+4:], uint32(len(r.ChallengeLines)))
	for i, l := range r.ChallengeLines {
		text(out[lines+8+8*i:], l)
	}
	return append(out, strs.Bytes()...)
}

var recordsMu sync.Mutex // gw test 同时运行几个测试

// recordsFile 把纪录段写到 build/records.bin，给 Host Runtime 的 --records；游戏没有声明时返回空字符串。
func recordsFile(m *manifest) (string, error) {
	if m.Records == nil {
		return "", nil
	}
	recordsMu.Lock()
	defer recordsMu.Unlock()
	dir := filepath.Join(m.dir, "build")
	if m.dir == "" {
		dir = os.TempDir()
	}
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return "", err
	}
	path := filepath.Join(dir, "records.bin")
	data := m.Records.bytes()
	if old, err := os.ReadFile(path); err == nil && bytes.Equal(old, data) {
		return path, nil
	}
	tmp := fmt.Sprintf("%s.%d.tmp", path, os.Getpid())
	if err := os.WriteFile(tmp, data, 0o644); err != nil {
		return "", err
	}
	return path, os.Rename(tmp, path)
}
