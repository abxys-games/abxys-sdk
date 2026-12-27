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

// records is "records" in game.json: ranked modes and achievements (see docs/records.md for the rules and
// docs/game-package.md for the fields). gw pack writes it as the record section of the game package
// (gwp_records in gwp.h), and the Host Runtime reads the same bytes with --records.
type records struct {
	Modes          []recordMode        `json:"modes"`
	Achievements   []achievement       `json:"achievements"`
	ChallengeLines []map[string]string `json:"challenge_lines"` // challenge lines added by the game, listed after the 8 of the platform
}

type recordMode struct {
	ID      string            `json:"id"`
	Name    map[string]string `json:"name"`    // "en" and "zh"
	Measure map[string]string `json:"measure"` // a short text: what is compared
	Better  string            `json:"better"`  // "higher" or "lower"
	Display string            `json:"display"` // "number", "time" or "grade"
	Unit    map[string]string `json:"unit"`    // unit of the number, optional
	Grades  []string          `json:"grades"`  // names of the grades from low to high, if display is "grade"
	Max     int64             `json:"max"`     // highest possible score; for a grade with a number, the highest number
	Balance int               `json:"balance"` // balance version, 1 if omitted
	Daily   bool              `json:"daily"`   // daily run: only a leaderboard for today, and the seed is gw_record_today()
}

type achievement struct {
	ID          string            `json:"id"`
	Name        map[string]string `json:"name"`
	Description map[string]string `json:"description"` // how to unlock it
	Hidden      bool              `json:"hidden"`      // the name and description are not shown until it is unlocked
}

// Same as in sdk/include/gw/gwp.h.
const (
	recordModesMax        = 8
	recordAchievementsMax = 64
	recordIDLen           = 16
	recordGradesMax       = 24
	gradeLen              = 8
	gwpModeSize           = 244
	gwpAchievementSize    = 36
	challengeLinesMax     = 4
	gwpLinesSize          = 40         // gwp_lines: magic, number of lines, 4 lines in two languages
	gwpLinesMagic         = 0x4C435747 // "GWCL"
	gwpModeDaily          = 1          // GWP_MODE_DAILY in gwp_mode.flags
)

var (
	recordID     = regexp.MustCompile(`^[a-z0-9][a-z0-9-]{0,14}$`)
	gradeName    = regexp.MustCompile(`^[!-~]{1,7}$`) // visible ASCII, at most 7 characters
	betterCodes  = map[string]byte{"higher": 0, "lower": 1}
	displayCodes = map[string]byte{"number": 0, "time": 1, "grade": 2}
	textLangs    = []string{"en", "zh"} // indexed by GW_LANG_*
)

// checkText checks a text in two languages: en and zh are required, no other language is allowed, and each has
// at most limit characters.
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

// check checks the declaration and returns the first error (an empty string if there is none). It also sets a
// missing balance version to 1.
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

// bytes is the content of the record section: the header, the fixed-size modes and achievements, the challenge
// lines, and finally the strings (offsets are relative to the start of the section).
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

var recordsMu sync.Mutex // gw test runs several tests at once

// recordsFile writes the record section to build/records.bin, for --records of the Host Runtime. It returns an
// empty string if the game declares none.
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
