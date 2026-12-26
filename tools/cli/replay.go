package main

// gw replay：重放设备录下的输入（格式见 sdk/include/gw/gwr.h），在桌面（Host Runtime）或 gwemu 里
// 用录制的种子、开始时的存档和每帧的按键重新运行，输出游戏导出的状态和它的哈希；对局的录制按录下的对局信息、
// 每帧按席位给按键，另外输出状态哈希链（gw_match_check）和游戏报的结果。
// 同一份录制在两处的哈希相同，说明桌面能复现设备上发生的事。

import (
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"hash/crc32"
	"io"
	"os"
	"path/filepath"
	"slices"
	"sort"
	"strconv"
	"strings"
)

// 与 sdk/include/gw/gwr.h 一致。
const (
	gwrMagic           = 0x50525747
	gwrFormat          = 3
	gwrHeaderSize      = 96
	gwrFramesUnknown   = 0xFFFFFFFF
	gwrSavesIncomplete = 1
	gwrEvents          = 2
	gwrMatch           = 8
	gwrMaxEvents       = 64
	gwMatchSize        = 344        // sizeof(gw_match)，sdk/include/gw/gw_api.h
	gwEventMenuClosed  = 9          // sdk/include/gw/gw_api.h
	gwSaveMagic        = 0x56535747 // sdk/src/core/gw_save.h
)

type replayFile struct {
	GameID  string
	Version [3]uint16
	FPS     uint8
	Flags   uint8
	Seed    uint32
	Day     uint32 // 每日一局的日期（gw_record_today()），0 是不知道
	Saves   map[uint32][]byte
	Match   []byte   // 对局：gw_match 的字节；单机是 nil
	Seats   int      // 每帧几个席位的按键：单机是 1，对局是 gw_match.seats
	Frames  []uint16 // 每帧的按键（GW_BUTTON_* 位掩码），按帧排、每帧 Seats 个；对局里带 0x8000 的席位已经离开
	Events  []replayEvent
}

// frames 是录了几帧。
func (r *replayFile) frames() int { return len(r.Frames) / r.Seats }

// frame 是第 i 帧各席位的按键。
func (r *replayFile) frame(i int) []uint16 { return r.Frames[i*r.Seats : (i+1)*r.Seats] }

// replayEvent：运行第 Frame 帧之前，系统向游戏发送了 Event。
type replayEvent struct {
	Frame, Event uint32
}

// encodeReplay 按 sdk/include/gw/gwr.h 的格式写一份录制：游戏的 id 和版本取自清单，开始时没有存档，
// frames 是每帧的按键，events 是系统事件（有时带事件表）。match 不为 nil 时是一局对局：文件头后面跟 gw_match，
// frames 按帧排、每帧 gw_match.seats 个。
func encodeReplay(m *manifest, seed, day uint32, match []byte, frames []uint16, events []replayEvent) []byte {
	le := binary.LittleEndian
	h := make([]byte, gwrHeaderSize)
	le.PutUint32(h, gwrMagic)
	le.PutUint16(h[4:], gwrFormat)
	le.PutUint16(h[6:], gwrHeaderSize)
	copy(h[8:72], m.ID)
	if sv := semver.FindStringSubmatch(m.Version); sv != nil {
		for i := 0; i < 3; i++ {
			v, _ := strconv.Atoi(sv[i+1])
			le.PutUint16(h[72+2*i:], uint16(v))
		}
	}
	h[78] = uint8(m.FPS)
	seats := 1
	if match != nil {
		h[79] |= gwrMatch
		seats = int(match[5])
	}
	if len(events) > 0 {
		h[79] |= gwrEvents
	}
	le.PutUint32(h[80:], seed)
	le.PutUint32(h[88:], uint32(len(frames)/seats))
	le.PutUint32(h[92:], day)
	out := append(h, match...)
	for _, b := range frames {
		out = le.AppendUint16(out, b)
	}
	if len(events) > 0 {
		out = le.AppendUint32(out, uint32(len(events)))
		for _, e := range events {
			out = le.AppendUint32(out, e.Frame)
			out = le.AppendUint32(out, e.Event)
		}
	}
	return out
}

// readReplay 解析 .gwr 文件。
func readReplay(data []byte) (*replayFile, error) {
	le := binary.LittleEndian
	if len(data) < gwrHeaderSize || le.Uint32(data) != gwrMagic {
		return nil, errors.New("not a gwgo input recording (bad magic)")
	}
	if f := le.Uint16(data[4:]); f != gwrFormat {
		return nil, fmt.Errorf("recording format %d is not supported", f)
	}
	hsize := int(le.Uint16(data[6:]))
	r := &replayFile{FPS: data[78], Flags: data[79], Seed: le.Uint32(data[80:]), Day: le.Uint32(data[92:]), Saves: map[uint32][]byte{}}
	r.GameID = strings.TrimRight(string(data[8:72]), "\x00")
	for i := range r.Version {
		r.Version[i] = le.Uint16(data[72+2*i:])
	}
	saveBytes, frames := int(le.Uint32(data[84:])), le.Uint32(data[88:])
	r.Seats = 1
	if r.Flags&gwrMatch != 0 {
		if hsize < gwrHeaderSize || hsize+gwMatchSize > len(data) || le.Uint32(data[hsize:]) != gwMatchSize ||
			data[hsize+5] < 1 || data[hsize+5] > maxSeats {
			return nil, errors.New("the match header in the recording is damaged")
		}
		r.Match = data[hsize : hsize+gwMatchSize]
		r.Seats = int(data[hsize+5])
		hsize += gwMatchSize
	}
	if hsize < gwrHeaderSize || hsize+saveBytes > len(data) {
		return nil, errors.New("the recording is truncated")
	}
	for off := hsize; off+8 <= hsize+saveBytes; {
		slot, n := le.Uint32(data[off:]), int(le.Uint32(data[off+4:]))
		if slot > 4 || off+8+n > hsize+saveBytes { // 槽 4 是系统存的纪录
			return nil, errors.New("the save snapshot in the recording is damaged")
		}
		r.Saves[slot] = data[off+8 : off+8+n]
		off += 8 + (n+3)&^3
	}
	body := data[hsize+saveBytes:]
	n := len(body) / (2 * r.Seats)
	if frames != gwrFramesUnknown && int(frames) < n {
		n = int(frames)
	}
	r.Frames = make([]uint16, n*r.Seats)
	for i := range r.Frames {
		r.Frames[i] = le.Uint16(body[2*i:])
	}
	if r.Flags&gwrEvents != 0 && frames != gwrFramesUnknown {
		tab := body[2*len(r.Frames):]
		if len(tab) < 4 || le.Uint32(tab) > gwrMaxEvents || len(tab) < 4+8*int(le.Uint32(tab)) {
			return nil, errors.New("the event table in the recording is damaged")
		}
		for i := 0; i < int(le.Uint32(tab)); i++ {
			r.Events = append(r.Events, replayEvent{le.Uint32(tab[4+8*i:]), le.Uint32(tab[8+8*i:])})
		}
	}
	return r, nil
}

// writeSave 按 sdk/src/core/gw_save.c 的格式写一个槽的 A 份（序号 1）。
func writeSave(dir string, slot uint32, data []byte) error {
	h := make([]byte, 16)
	le := binary.LittleEndian
	le.PutUint32(h, gwSaveMagic)
	le.PutUint32(h[4:], 1)
	le.PutUint32(h[8:], uint32(len(data)))
	le.PutUint32(h[12:], crc32.ChecksumIEEE(data))
	return os.WriteFile(filepath.Join(dir, fmt.Sprintf("slot-%d.a", slot)), append(h, data...), 0o644)
}

// stateHash 与固件的 api_state_hash 相同：key 按字节序排列，依次把 key、一个 0 字节、4 字节小端长度和数据算进 CRC-32。
func stateHash(state map[string][]byte) uint32 {
	keys := make([]string, 0, len(state))
	for k := range state {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	h := crc32.NewIEEE()
	for _, k := range keys {
		var n [4]byte
		binary.LittleEndian.PutUint32(n[:], uint32(len(state[k])))
		h.Write([]byte(k))
		h.Write([]byte{0})
		h.Write(n[:])
		h.Write(state[k])
	}
	return h.Sum32()
}

type replayResult struct {
	Project string `json:"project"`
	File    string `json:"file"`
	Mode    string `json:"mode"` // host、emu 或 device
	Game    string `json:"game"`
	Seed    uint32 `json:"seed"`
	Frames  int    `json:"frames"` // 实际运行的帧数（游戏提前请求退出时比录制的少）
	Saves   int    `json:"saves"`  // 录制开始时有存档的槽数
	Hash    string `json:"hash"`
	// --device：每帧（更新加绘制）在设备上的耗时，微秒。高性能掌机上要稳定 60 帧，最长不能超过 frameBudgetUS。
	FrameAvgUS uint32 `json:"frame_avg_us,omitempty"`
	FrameMaxUS uint32 `json:"frame_max_us,omitempty"`
	FrameMaxAt uint32 `json:"frame_max_at,omitempty"`
	// 重放结束时的画面（--screenshot：Host Runtime 上是游戏的画面，--device 是整块屏幕）。
	Screenshot string `json:"screenshot,omitempty"`
	// 对局的录制：重放到最后的状态哈希链和游戏报的结果。
	Match *replayMatch      `json:"match,omitempty"`
	State map[string]string `json:"state"`
	Log   []string          `json:"log"`
}

// replayMatch 是对局重放的结果：gw_match_check 的哈希链和次数，游戏有没有调 gw_match_end，以及它报的名次、通关和分数。
type replayMatch struct {
	Chain   string `json:"chain"`
	Checks  int    `json:"checks"`
	Ended   bool   `json:"ended"`
	Places  string `json:"places"` // 各队的名次，逗号分开
	Cleared int    `json:"cleared"`
	Score   int    `json:"score"`
}

func (m matchState) replay() *replayMatch {
	return &replayMatch{Chain: m.chain, Checks: m.checks, Ended: m.ended, Places: m.places, Cleared: m.cleared, Score: m.score}
}

func cmdReplay(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("replay")
	var remote remoteReplay
	if newRemoteReplay != nil {
		remote = newRemoteReplay(fs)
	}
	shot := fs.String("screenshot", "", "save the screen at the end of the replay as a PNG")
	pos, code, done := parseArgs(fs, "replay", args, 2, stdout, stderr)
	if done {
		return code
	}
	out := newOutput("replay")
	res := &replayResult{Mode: "host", State: map[string]string{}, Log: []string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			if res.Hash != "" {
				fmt.Fprintf(w, "replayed %d frames of %s (%s, seed %d): state hash %s\n", res.Frames, res.Game, res.Mode, res.Seed, res.Hash)
			}
			if m := res.Match; m != nil {
				fmt.Fprintf(w, "match: hash chain %s after %d checks", m.Chain, m.Checks)
				if m.Ended {
					fmt.Fprintf(w, ", result: places %s, cleared %d, score %d", m.Places, m.Cleared, m.Score)
				} else {
					fmt.Fprint(w, ", not ended")
				}
				fmt.Fprintln(w)
			}
			if res.Mode == "device" && res.FrameMaxUS != 0 {
				fmt.Fprintf(w, "frame time on the device: avg %.2f ms, max %.2f ms at frame %d (60 FPS needs at most %.0f ms)\n",
					float64(res.FrameAvgUS)/1000, float64(res.FrameMaxUS)/1000, res.FrameMaxAt, float64(frameBudgetUS)/1000)
			}
		})
	}
	if len(pos) == 0 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "no recording given",
			Fix: "gw replay [GAME_DIR] FILE.gwr (the device writes /system/replays/last.gwr)"})
		return finish()
	}
	res.Project, res.File = ".", pos[len(pos)-1]
	if len(pos) == 2 {
		res.Project = pos[0]
	}
	data, err := os.ReadFile(res.File)
	var rec *replayFile
	if err == nil {
		rec, err = readReplay(data)
	}
	if err != nil {
		out.fail(exitFailed, problem{Code: "replay.bad_file", Message: err.Error()})
		return finish()
	}
	res.Game, res.Seed, res.Saves = rec.GameID, rec.Seed, len(rec.Saves)
	id := ""
	if remote != nil {
		var code int
		var p *problem
		if id, code, p = remote.prepare(res); p != nil {
			out.fail(code, *p)
			return finish()
		}
	}
	var m *manifest
	if id == "" {
		var p *problem
		if m, p = loadManifest(res.Project); p != nil {
			out.fail(exitFailed, *p)
			return finish()
		}
		id = m.ID
	}
	if id != rec.GameID {
		out.fail(exitFailed, problem{Code: "replay.wrong_game",
			Message: fmt.Sprintf("the recording is of %s, this game is %s", rec.GameID, id),
			Fix:     "run gw replay in the directory of the game that was recorded"})
		return finish()
	}
	if rec.Flags&gwrSavesIncomplete != 0 {
		res.Log = append(res.Log, "warning: a save was too big for the snapshot; the replay may differ")
	}
	var state map[string][]byte
	if remote != nil && remote.active() {
		state, err = remote.replay(id, *shot, out, res, !*jsonOut, stderr)
	} else {
		state, err = replayHost(res.Project, m, rec, res, !*jsonOut, stderr, *shot)
	}
	if err != nil {
		if out.OK {
			out.fail(exitFailed, problem{Code: "replay.failed", Message: err.Error(), Fix: "read the log"})
		}
		return finish()
	}
	for k, v := range state {
		res.State[k] = hex.EncodeToString(v)
	}
	res.Hash = fmt.Sprintf("%08x", stateHash(state))
	if res.Mode == "device" && res.FrameMaxUS > frameBudgetUS {
		out.fail(exitFailed, problem{Code: "replay.too_slow",
			Message: fmt.Sprintf("frame %d took %.2f ms on the device; 60 FPS leaves %.0f ms for the game's update and drawing",
				res.FrameMaxAt, float64(res.FrameMaxUS)/1000, float64(frameBudgetUS)/1000),
			Fix: "draw less in that frame (see the draw peak in gw test), or do less work per frame"})
	}
	return finish()
}

// frameBudgetUS 是高性能掌机上每帧留给游戏（更新加绘制）的时间：16.7ms 的一帧减去放大显示、混音和系统的开销
// （RG34XX 上实测约 2ms），再留一点余量。docs/target-rg34xx.md 的“性能约束”。
const frameBudgetUS = 12000

func replayHost(dir string, m *manifest, rec *replayFile, res *replayResult, live bool, stderr io.Writer, shot string) (map[string][]byte, error) {
	bin, p := buildHost(dir, false)
	if p != nil {
		return nil, errors.New(p.Message)
	}

	saveDir, err := os.MkdirTemp("", "gw-replay-saves-")
	if err != nil {
		return nil, err
	}
	defer os.RemoveAll(saveDir)
	for slot, data := range rec.Saves {
		if err := writeSave(saveDir, slot, data); err != nil {
			return nil, err
		}
	}
	log := &logBuffer{}
	if live {
		log.forward = stderr
	}
	defer func() { res.Log = append(res.Log, log.lines(200)...) }()
	// 在档位默认的设备上重放（与 gw run 相同）：录制里没有画面宽度，宽度也不影响状态。
	plat, err := loadPlatform(platformFor(m, ""))
	if err != nil {
		return nil, err
	}
	assets, p := buildAssets(dir, plat.runTier(m))
	if p != nil {
		return nil, errors.New(p.Message)
	}
	pargs, prob := plat.gameArgs(m)
	if prob != nil {
		return nil, errors.New(prob.Message)
	}
	hargs := append(append(hostArgs(m, plat.runTier(m), assets, saveDir, rec.Seed), "--today", strconv.FormatUint(uint64(rec.Day), 10)), pargs...)
	if rec.Match != nil {
		hargs = append(hargs, "--match", hex.EncodeToString(rec.Match))
	}
	h, err := startHost(bin, hargs, log)
	if err != nil {
		return nil, err
	}
	// 连续相同的按键合成一次 step（对局是 seats）；遇到事件的帧号时先发事件。
	events := rec.Events
	for i, n := 0, rec.frames(); i < n; {
		for len(events) > 0 && int(events[0].Frame) <= i {
			if err := h.event(int(events[0].Event)); err != nil {
				h.kill()
				return nil, err
			}
			events = events[1:]
		}
		j := i
		for j < n && slices.Equal(rec.frame(j), rec.frame(i)) && (len(events) == 0 || j < int(events[0].Frame)) {
			j++
		}
		var got int
		var exited bool
		if rec.Match != nil {
			got, exited, err = h.seats(j-i, rec.frame(i))
		} else {
			got, exited, err = h.step(j-i, uint32(rec.Frames[i]))
		}
		res.Frames = got
		if err != nil {
			h.kill()
			return nil, err
		}
		if exited {
			break
		}
		i = j
	}
	if rec.Match != nil {
		ms, err := h.match()
		if err != nil {
			h.kill()
			return nil, err
		}
		res.Match = ms.replay()
	}
	if shot != "" {
		img, err := h.shot()
		if err == nil {
			err = img.WritePNG(shot)
		}
		if err != nil {
			h.kill()
			return nil, err
		}
		res.Screenshot = shot
	}
	st, err := h.state()
	if err != nil {
		h.kill()
		return nil, err
	}
	return st, h.close()
}
