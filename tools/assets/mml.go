package assets

import (
	"fmt"
	"strconv"
	"strings"
)

// MML 音乐（assets/*.mml），由芯片风格的合成器渲染。示例：
//
//	// 注释
//	t140
//	A @0 v12 o4 l8 cdefgab>c
//	B @2 v10 o3 l4 [c g]4
//
// 以大写字母 A–H 开头的行属于对应的声部，同一声部可以写多行。命令：
//
//	c d e f g a b   音符，后面可跟 + 或 #（升）、-（降）、长度（1 2 4 8 16 32 64 及三连音 3 6 12 24 48）和 .（附点）
//	r               休止符，可跟长度和附点
//	o<n>  < >       八度（0–8，默认 4）、降一个八度、升一个八度
//	l<n>            默认长度（默认 4）
//	v<n>            音量 0–15（默认 12）
//	@<n>            波形：0 方波 50%，1 方波 25%，2 三角波，3 锯齿波，4 噪声，5 正弦波
//	k<n>            衰减：发声后在 n/100 秒内先快后慢地淡下去（像拨弦、钢琴），0 是一直响到松开（默认）
//	q<n>            发声时长占音符的 n/8（默认 7）
//	t<n>            速度（每分钟四分音符数，默认 120，整首曲子只能有一个速度）
//	[ ... ]<n>      重复 n 次（默认 2），可以嵌套
//	L               循环点：循环播放时，播完后回到这里而不是开头（前面的是只播一次的前奏）。
//	                几个声部都写时必须在同一时刻

const ticksPerWhole = 192

// 第 4 八度 C..B 的频率（毫赫兹），其他八度按 2 的幂换算。
var octave4 = [12]int64{261626, 277183, 293665, 311127, 329628, 349228, 369994, 391995, 415305, 440000, 466164, 493883}

type mmlNote struct {
	start, dur int64 // 以 tick 计
	freq       int64 // 毫赫兹，0 表示休止
	vol, wave  int
	gate       int
	decay      int // 衰减时间（采样数），0 表示不衰减
}

type mmlParser struct {
	file  string
	line  int
	text  string
	pos   int
	tempo int
}

func (p *mmlParser) errf(format string, a ...any) error {
	return &Error{p.file, p.line, fmt.Sprintf("column %d: ", p.pos+1) + fmt.Sprintf(format, a...)}
}

func (p *mmlParser) number() (int, bool) {
	start := p.pos
	for p.pos < len(p.text) && p.text[p.pos] >= '0' && p.text[p.pos] <= '9' {
		p.pos++
	}
	if start == p.pos {
		return 0, false
	}
	n, err := strconv.Atoi(p.text[start:p.pos])
	return n, err == nil
}

type mmlState struct {
	octave, length, vol, wave, gate, decay int
	tick                                   int64
	notes                                  []mmlNote
	loopTick                               int64 // L 标的循环点；-1 表示没标
	loopLine                               int
}

func (p *mmlParser) length(st *mmlState) (int64, error) {
	l := st.length
	if n, ok := p.number(); ok {
		l = n
	}
	if l <= 0 || ticksPerWhole%l != 0 {
		return 0, p.errf("note length %d is not supported (use 1 2 3 4 6 8 12 16 24 32 48 64)", l)
	}
	t := int64(ticksPerWhole / l)
	if p.pos < len(p.text) && p.text[p.pos] == '.' {
		p.pos++
		if t%2 != 0 {
			return 0, p.errf("dotted 1/%d is not supported", l)
		}
		t += t / 2
	}
	return t, nil
}

// parseSeq 解析到行尾或遇到 ']' 为止。
func (p *mmlParser) parseSeq(st *mmlState, depth int) error {
	for p.pos < len(p.text) {
		c := p.text[p.pos]
		p.pos++
		switch {
		case c == ' ' || c == '\t' || c == '|':
		case c == ']':
			if depth == 0 {
				return p.errf("']' without '['")
			}
			p.pos--
			return nil
		case c == '[':
			// 记下循环体的起点，解析一遍后按次数重复它产生的音符。
			before := len(st.notes)
			t0 := st.tick
			if err := p.parseSeq(st, depth+1); err != nil {
				return err
			}
			if p.pos >= len(p.text) || p.text[p.pos] != ']' {
				return p.errf("'[' without ']'")
			}
			p.pos++
			times, ok := p.number()
			if !ok {
				times = 2
			}
			if times < 1 || times > 64 {
				return p.errf("repeat count must be 1..64")
			}
			body := append([]mmlNote(nil), st.notes[before:]...)
			span := st.tick - t0
			for r := 1; r < times; r++ {
				for _, n := range body {
					n.start += span * int64(r)
					st.notes = append(st.notes, n)
				}
			}
			st.tick += span * int64(times-1)
		case c == 'o':
			n, ok := p.number()
			if !ok || n > 8 {
				return p.errf("o needs an octave 0..8")
			}
			st.octave = n
		case c == '<':
			st.octave = max(st.octave-1, 0)
		case c == '>':
			st.octave = min(st.octave+1, 8)
		case c == 'l':
			n, ok := p.number()
			if !ok || n <= 0 || ticksPerWhole%n != 0 {
				return p.errf("l needs a length like 4 or 8")
			}
			st.length = n
		case c == 'v':
			n, ok := p.number()
			if !ok || n > 15 {
				return p.errf("v needs a volume 0..15")
			}
			st.vol = n
		case c == '@':
			n, ok := p.number()
			if !ok || n > 5 {
				return p.errf("@ needs a wave 0..5")
			}
			st.wave = n
		case c == 'k':
			n, ok := p.number()
			if !ok || n > 500 {
				return p.errf("k needs a decay time 0..500 (hundredths of a second)")
			}
			st.decay = n * SoundRate / 100
		case c == 'q':
			n, ok := p.number()
			if !ok || n < 1 || n > 8 {
				return p.errf("q needs 1..8")
			}
			st.gate = n
		case c == 'L':
			if depth != 0 {
				return p.errf("L (the loop point) cannot be inside [ ]")
			}
			if st.loopTick >= 0 {
				return p.errf("L is given twice in this voice")
			}
			st.loopTick, st.loopLine = st.tick, p.line
		case c == 't':
			n, ok := p.number()
			if !ok || n < 20 || n > 400 {
				return p.errf("t needs a tempo 20..400")
			}
			if p.tempo != 0 && p.tempo != n {
				return p.errf("only one tempo per song is supported (already %d)", p.tempo)
			}
			p.tempo = n
		case c == 'r':
			t, err := p.length(st)
			if err != nil {
				return err
			}
			st.tick += t
		case strings.IndexByte("cdefgab", c) >= 0:
			semi := map[byte]int{'c': 0, 'd': 2, 'e': 4, 'f': 5, 'g': 7, 'a': 9, 'b': 11}[c]
			if p.pos < len(p.text) && (p.text[p.pos] == '+' || p.text[p.pos] == '#') {
				semi++
				p.pos++
			} else if p.pos < len(p.text) && p.text[p.pos] == '-' {
				semi--
				p.pos++
			}
			oct := st.octave
			if semi < 0 {
				semi, oct = semi+12, oct-1
			} else if semi > 11 {
				semi, oct = semi-12, oct+1
			}
			t, err := p.length(st)
			if err != nil {
				return err
			}
			f := octave4[semi]
			if oct >= 4 {
				f <<= uint(oct - 4)
			} else if oct >= 0 {
				f >>= uint(4 - oct)
			}
			st.notes = append(st.notes, mmlNote{start: st.tick, dur: t, freq: f, vol: st.vol, wave: st.wave, gate: st.gate, decay: st.decay})
			st.tick += t
		default:
			return p.errf("unknown command %q", c)
		}
	}
	return nil
}

// compileMML 把 MML 渲染成 22050Hz 单声道采样。loopBlock 是循环点所在的数据块（没标 L 时是 0，从头循环）：
// 循环点必须落在块的边界上，所以在开头补一小段静音（不到一块，约 23 毫秒）把它对齐。
// note 是要告诉作者的话（不是错误）：循环的曲子各声部长短不一，多半是写漏或多写了，短的那个声部每一遍末尾会空着。
func compileMML(file string, data []byte) (samples []int16, loopBlock int, note string, err error) {
	voices := map[byte]*mmlState{}
	var order []byte
	p := &mmlParser{file: file}
	for i, raw := range strings.Split(string(data), "\n") {
		line := strings.TrimSpace(raw)
		if c := strings.Index(line, "//"); c >= 0 {
			line = strings.TrimSpace(line[:c])
		}
		if line == "" {
			continue
		}
		p.line, p.pos = i+1, 0
		var st *mmlState
		voice := line[0] >= 'A' && line[0] <= 'H' && (len(line) == 1 || line[1] == ' ' || line[1] == '\t')
		if voice {
			st = voices[line[0]]
			if st == nil {
				st = &mmlState{octave: 4, length: 4, vol: 12, gate: 7, loopTick: -1}
				voices[line[0]] = st
				order = append(order, line[0])
			}
			p.text = line[1:]
		} else {
			// 声部之外只允许全局的速度设置。
			st = &mmlState{octave: 4, length: 4, vol: 12, gate: 7, loopTick: -1}
			p.text = line
		}
		if err := p.parseSeq(st, 0); err != nil {
			return nil, 0, "", err
		}
		if !voice && (len(st.notes) > 0 || st.tick > 0) {
			return nil, 0, "", &Error{file, p.line, "notes must be inside a voice line starting with A..H"}
		}
		if !voice && st.loopTick >= 0 {
			return nil, 0, "", &Error{file, p.line, "L (the loop point) must be inside a voice line starting with A..H"}
		}
	}
	if len(voices) == 0 {
		return nil, 0, "", &Error{file, 0, "no voices (lines starting with A..H)"}
	}
	// 循环点：标了 L 的声部必须标在同一时刻。
	loopTick := int64(-1)
	for _, c := range order {
		st := voices[c]
		if st.loopTick < 0 {
			continue
		}
		if loopTick >= 0 && st.loopTick != loopTick {
			return nil, 0, "", &Error{file, st.loopLine, fmt.Sprintf("voice %c puts L at a different time than the other voices", c)}
		}
		loopTick = st.loopTick
	}
	tempo := int64(p.tempo)
	if tempo == 0 {
		tempo = 120
	}
	// tick 到采样：一个全音符是 4 拍。
	toSample := func(t int64) int64 { return t * SoundRate * 240 / (tempo * ticksPerWhole) }
	first, last := order[0], order[0]
	for _, c := range order {
		if voices[c].tick < voices[first].tick {
			first = c
		}
		if voices[c].tick > voices[last].tick {
			last = c
		}
	}
	if d := toSample(voices[last].tick - voices[first].tick); d > 0 {
		note = fmt.Sprintf("voice %c ends %d ms before voice %c: check the note lengths, or fill the end with rests", first, d*1000/SoundRate, last)
	}
	const release = 256
	var end int64
	for _, st := range voices {
		end = max(end, toSample(st.tick))
	}
	if end > SoundRate*300 {
		return nil, 0, "", &Error{file, 0, "song is longer than 5 minutes"}
	}
	pad := int64(0)
	if loopTick > 0 {
		at := toSample(loopTick)
		if at >= end {
			return nil, 0, "", &Error{file, 0, "L (the loop point) is at the end of the song"}
		}
		per := int64(SoundBlock-blockHeaderSize) * 2
		pad = (per - at%per) % per
		loopBlock = int((at + pad) / per)
	}
	mix := make([]int32, end)
	for _, c := range order {
		for _, n := range voices[c].notes {
			s0 := toSample(n.start)
			on := toSample(n.start+n.dur*int64(n.gate)/8) - s0
			wave, duty := n.wave, uint32(32768)
			switch n.wave {
			case 0:
				wave = waveSquare
			case 1:
				wave, duty = waveSquare, 16384
			case 2:
				wave = waveTriangle
			case 3:
				wave = waveSaw
			case 5:
				wave = waveSine
			default:
				wave = waveNoise
			}
			o := newOsc(wave, duty)
			amp := int64(7000 * n.vol / 15)
			for i := int64(0); i < on+release && s0+i < end; i++ {
				env := int64(65536)
				if i < 64 {
					env = i * 1024
				} else if i >= on {
					env = (on + release - i) * 65536 / release
				}
				if n.decay > 0 { // 衰减：(1 - t/decay)³，到 decay 后静音
					u := max(int64(n.decay)-i, 0) * 65536 / int64(n.decay)
					env = env * (u * u >> 16 * u >> 16) >> 16
				}
				mix[s0+i] += int32(int64(o.next(n.freq)) * amp >> 15 * env >> 16)
			}
		}
	}
	out := make([]int16, pad+int64(len(mix)))
	for i, v := range mix {
		out[pad+int64(i)] = int16(min(max(v, -32768), 32767))
	}
	return out, loopBlock, note, nil
}
