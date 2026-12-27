package assets

import (
	"fmt"
	"strconv"
	"strings"
)

// MML music (assets/*.mml), rendered by a chip-style synthesizer. Example:
//
//	// comment
//	t140
//	A @0 v12 o4 l8 cdefgab>c
//	B @2 v10 o3 l4 [c g]4
//
// A line that starts with an upper case letter A–H belongs to that voice. A voice can have several lines.
// Commands:
//
//	c d e f g a b   notes, optionally followed by + or # (sharp), - (flat), a length (1 2 4 8 16 32 64, and 3 6 12 24 48
//	                for triplets) and . (dotted)
//	r               rest, optionally followed by a length and a dot
//	o<n>  < >       octave (0–8, default 4), one octave down, one octave up
//	l<n>            default length (default 4)
//	v<n>            volume 0–15 (default 12)
//	@<n>            wave: 0 square 50%, 1 square 25%, 2 triangle, 3 sawtooth, 4 noise, 5 sine
//	k<n>            decay: the note fades out within n/100 seconds, fast at first and then slowly (like a plucked string
//	                or a piano); 0 sounds until the note is released (default)
//	q<n>            the note sounds for n/8 of its length (default 7)
//	t<n>            tempo (quarter notes per minute, default 120; a piece can have only one tempo)
//	[ ... ]<n>      repeat n times (default 2), can be nested
//	L               loop point: when looping, playback returns here instead of to the beginning (the part before it is
//	                an intro that plays once). If several voices have it, it must be at the same time in all of them

const ticksPerWhole = 192

// Frequencies of C..B in octave 4 (in millihertz). Other octaves are scaled by powers of 2.
var octave4 = [12]int64{261626, 277183, 293665, 311127, 329628, 349228, 369994, 391995, 415305, 440000, 466164, 493883}

type mmlNote struct {
	start, dur int64 // in ticks
	freq       int64 // millihertz, 0 is a rest
	vol, wave  int
	gate       int
	decay      int // decay time (in samples), 0 means no decay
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
	loopTick                               int64 // loop point set by L; -1 if not set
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

// parseSeq parses to the end of the line or to a ']'.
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
			// Remember where the loop body starts, parse it once, then repeat the notes it produced.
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

// compileMML renders MML to 22050 Hz mono samples. loopBlock is the data block of the loop point (0 if there is
// no L, to loop from the beginning). A loop point must lie on a block boundary, so a short silence is added at
// the beginning to align it (less than one block, about 23 ms). note is a message for the author (not an
// error): if the voices of a looping piece differ in length, some notes are probably missing or extra, and the
// short voice is silent at the end of every pass.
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
			// Outside the voices only the global tempo is allowed.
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
	// Loop point: all voices with an L must have it at the same time.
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
	// From ticks to samples: a whole note is 4 beats.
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
				if n.decay > 0 { // decay: (1 - t/decay)³, silent after decay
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
