package assets

import (
	"bytes"
	"encoding/json"
	"fmt"
	"math"
)

// The synthesizer uses only integer arithmetic, so its output is byte-identical on every platform
// (floating-point parameters are converted to integers as soon as they are read).

// sinQuarter is the same as sin_table in sdk/src/game/gw_math.c: round(sin(i·π/512)·65536).
var sinQuarter = [257]int32{
	0, 402, 804, 1206, 1608, 2010, 2412, 2814, 3216, 3617, 4019, 4420,
	4821, 5222, 5623, 6023, 6424, 6824, 7224, 7623, 8022, 8421, 8820, 9218,
	9616, 10014, 10411, 10808, 11204, 11600, 11996, 12391, 12785, 13180, 13573, 13966,
	14359, 14751, 15143, 15534, 15924, 16314, 16703, 17091, 17479, 17867, 18253, 18639,
	19024, 19409, 19792, 20175, 20557, 20939, 21320, 21699, 22078, 22457, 22834, 23210,
	23586, 23961, 24335, 24708, 25080, 25451, 25821, 26190, 26558, 26925, 27291, 27656,
	28020, 28383, 28745, 29106, 29466, 29824, 30182, 30538, 30893, 31248, 31600, 31952,
	32303, 32652, 33000, 33347, 33692, 34037, 34380, 34721, 35062, 35401, 35738, 36075,
	36410, 36744, 37076, 37407, 37736, 38064, 38391, 38716, 39040, 39362, 39683, 40002,
	40320, 40636, 40951, 41264, 41576, 41886, 42194, 42501, 42806, 43110, 43412, 43713,
	44011, 44308, 44604, 44898, 45190, 45480, 45769, 46056, 46341, 46624, 46906, 47186,
	47464, 47741, 48015, 48288, 48559, 48828, 49095, 49361, 49624, 49886, 50146, 50404,
	50660, 50914, 51166, 51417, 51665, 51911, 52156, 52398, 52639, 52878, 53114, 53349,
	53581, 53812, 54040, 54267, 54491, 54714, 54934, 55152, 55368, 55582, 55794, 56004,
	56212, 56418, 56621, 56823, 57022, 57219, 57414, 57607, 57798, 57986, 58172, 58356,
	58538, 58718, 58896, 59071, 59244, 59415, 59583, 59750, 59914, 60075, 60235, 60392,
	60547, 60700, 60851, 60999, 61145, 61288, 61429, 61568, 61705, 61839, 61971, 62101,
	62228, 62353, 62476, 62596, 62714, 62830, 62943, 63054, 63162, 63268, 63372, 63473,
	63572, 63668, 63763, 63854, 63944, 64031, 64115, 64197, 64277, 64354, 64429, 64501,
	64571, 64639, 64704, 64766, 64827, 64884, 64940, 64993, 65043, 65091, 65137, 65180,
	65220, 65259, 65294, 65328, 65358, 65387, 65413, 65436, 65457, 65476, 65492, 65505,
	65516, 65525, 65531, 65535, 65536,
}

// sin4096 returns the sine of an angle (4096 per turn) as a 16.16 fixed-point number.
func sin4096(a uint32) int32 {
	a &= 4095
	q, r := a>>10, a&1023
	if q&1 != 0 {
		r = 1024 - r
	}
	i, frac := r>>2, int32(r&3)
	v := sinQuarter[i]
	if frac != 0 {
		v += (sinQuarter[i+1] - v) * frac / 4
	}
	if q >= 2 {
		return -v
	}
	return v
}

// Waves
const (
	waveSquare = iota
	waveTriangle
	waveSaw
	waveSine
	waveNoise
)

var waveNames = map[string]int{"square": waveSquare, "triangle": waveTriangle, "saw": waveSaw, "sine": waveSine, "noise": waveNoise}

// osc is a phase accumulator oscillator with an output of -32767..32767. Square and sawtooth waves are
// corrected with PolyBLEP at their jumps (band-limited): at 22050 Hz the harmonics of a naive square wave fold
// back into harsh noise, and the corrected wave sounds much cleaner.
type osc struct {
	wave  int
	duty  uint32 // phase during which the square wave is high
	phase uint32
	lfsr  uint32
	noise int32
}

func newOsc(wave int, dutyQ16 uint32) *osc {
	return &osc{wave: wave, duty: dutyQ16 << 16, lfsr: 0xACE1}
}

// polyBLEP is the correction near a discontinuity (full scale 32767). t is the phase and dt the phase step per
// sample, both in Q16.
func polyBLEP(t, dt int64) int64 {
	if dt <= 0 {
		return 0
	}
	if t < dt {
		x := t * 65536 / dt // 0..1
		return (2*x - x*x>>16 - 65536) * 32767 >> 16
	}
	if t > 65536-dt {
		x := (t - 65536) * 65536 / dt // -1..0
		return (x*x>>16 + 2*x + 65536) * 32767 >> 16
	}
	return 0
}

// next advances by one sample at frequency freq (in millihertz) and returns the output.
func (o *osc) next(freq int64) int32 {
	inc := uint32(uint64(freq) * (1 << 32) / (SoundRate * 1000))
	old := o.phase
	o.phase += inc
	t, dt := int64(old>>16), int64(inc>>16)
	switch o.wave {
	case waveSquare:
		v := int64(-32767)
		if old < o.duty {
			v = 32767
		}
		v += polyBLEP(t, dt) - polyBLEP((t-int64(o.duty>>16))&0xFFFF, dt)
		return int32(min(max(v, -32767), 32767))
	case waveTriangle:
		p := int32(old >> 15) // 0..131071
		if p < 65536 {
			return max(p-32768, -32767)
		}
		return 98303 - p
	case waveSaw:
		v := (t*2-65536)*32767>>16 - polyBLEP(t, dt)
		return int32(min(max(v, -32767), 32767))
	case waveSine:
		return min(sin4096(old>>20)>>1, 32767)
	default: // noise: a new random value every period; the higher the pitch, the more it hisses
		if o.phase < old || o.noise == 0 {
			bit := (o.lfsr ^ o.lfsr>>2 ^ o.lfsr>>3 ^ o.lfsr>>5) & 1
			o.lfsr = (o.lfsr>>1 | bit<<15) & 0xFFFF
			o.noise = max(int32(o.lfsr)-32768, -32767)
		}
		return o.noise
	}
}

// sfxLayer is one layer of sound. Without layers, a *.sfx.json file is one layer (sfxr-style parameters). With
// layers, each element is one layer; the layers are mixed together, and an echo can be added.
type sfxLayer struct {
	Wave         string     `json:"wave"`
	Freq         float64    `json:"freq"`
	FreqEnd      *float64   `json:"freq_end"`
	Slide        string     `json:"slide"` // pitch from freq to freq_end: linear (default) or fast (fast at first and then slowly, like an impact or a fall)
	Duty         *float64   `json:"duty"`
	Start        float64    `json:"start"` // start of this layer in seconds (only in layers)
	Attack       float64    `json:"attack"`
	Sustain      float64    `json:"sustain"`
	Decay        float64    `json:"decay"`
	DecayCurve   string     `json:"decay_curve"` // linear (default) or smooth (fast at first and then slowly, like the ring after a hit)
	VibratoDepth float64    `json:"vibrato_depth"`
	VibratoHz    float64    `json:"vibrato_hz"`
	Detune       float64    `json:"detune"` // in cents (-100..100): adds an oscillator that is this much higher, for a thicker sound
	Filter       *sfxFilter `json:"filter"`
	Volume       *float64   `json:"volume"`
}

// sfxFilter is the filter of a layer (a state variable filter whose cutoff can sweep from cutoff to
// cutoff_end).
type sfxFilter struct {
	Type      string   `json:"type"` // lowpass, highpass or bandpass
	Cutoff    float64  `json:"cutoff"`
	CutoffEnd *float64 `json:"cutoff_end"`
	Q         *float64 `json:"q"` // 0.5..8, default 0.7; larger values give a sharper peak near the cutoff
}

// sfxEcho is the echo of the whole sound effect: it repeats every delay seconds, multiplied by feedback each
// time, and is mixed in by mix.
type sfxEcho struct {
	Delay    float64 `json:"delay"`
	Feedback float64 `json:"feedback"`
	Mix      float64 `json:"mix"`
}

type sfxFile struct {
	sfxLayer
	Layers []sfxLayer `json:"layers"`
	Echo   *sfxEcho   `json:"echo"`
}

// fixed converts a floating-point parameter to an integer: multiply, then round (the explicit conversion keeps
// the compiler from fusing the multiply and add, so the result is the same on every platform).
func fixed(v, scale float64) int64 {
	return int64(math.Round(float64(v * scale)))
}

// compileSFX synthesizes sound effect parameters into samples.
func compileSFX(file string, data []byte) ([]int16, error) {
	var p sfxFile
	dec := json.NewDecoder(bytes.NewReader(data))
	dec.DisallowUnknownFields()
	if err := dec.Decode(&p); err != nil {
		return nil, &Error{file, 0, err.Error()}
	}
	bad := func(msg string) error { return &Error{file, 0, msg} }
	layers := p.Layers
	gain := int64(256)
	if len(layers) == 0 {
		layers = []sfxLayer{p.sfxLayer}
	} else {
		if p.Wave != "" || p.Freq != 0 || p.Attack+p.Sustain+p.Decay != 0 {
			return nil, bad("with layers, put wave, freq and the envelope inside each layer; the top level only has volume and echo")
		}
		if len(layers) > 8 {
			return nil, bad("at most 8 layers")
		}
		if p.Volume != nil {
			if *p.Volume < 0 || *p.Volume > 1 {
				return nil, bad("volume must be 0..1")
			}
			gain = fixed(*p.Volume, 256)
		}
	}
	var mix []int64
	for k, l := range layers {
		where := ""
		if len(p.Layers) > 0 {
			where = fmt.Sprintf("layer %d: ", k+1)
		}
		out, err := renderLayer(l)
		if err != nil {
			return nil, bad(where + err.Error())
		}
		at := fixed(l.Start, SoundRate)
		if len(p.Layers) == 0 && l.Start != 0 {
			return nil, bad("start is only for layers")
		}
		if l.Start < 0 || l.Start > 5 {
			return nil, bad(where + "start must be 0..5 seconds")
		}
		for int64(len(mix)) < at+int64(len(out)) {
			mix = append(mix, 0)
		}
		for i, v := range out {
			mix[at+int64(i)] += int64(v)
		}
	}
	if p.Echo != nil {
		e := p.Echo
		if e.Delay < 0.01 || e.Delay > 1 || e.Feedback < 0 || e.Feedback > 0.8 || e.Mix < 0 || e.Mix > 1 {
			return nil, bad("echo: delay must be 0.01..1 seconds, feedback 0..0.8, mix 0..1")
		}
		d, fb, wet := fixed(e.Delay, SoundRate), fixed(e.Feedback, 256), fixed(e.Mix, 256)
		// Echo tail: repeat until the echo mixed in is 40 dB below the original (at most 3 seconds). Reason:
		// sound effects stay in memory, and a tail that cannot be heard wastes space.
		tail, level := int64(0), int64(65536)*wet>>8
		for level > 655 && tail < 3*SoundRate {
			tail += d
			level = level * max(fb, 1) >> 8
		}
		dry := mix
		mix = make([]int64, int64(len(dry))+tail)
		copy(mix, dry)
		echo := make([]int64, len(mix))
		for i := d; i < int64(len(mix)); i++ {
			var x int64
			if i-d < int64(len(dry)) {
				x = dry[i-d]
			}
			echo[i] = x + echo[i-d]*fb>>8
			mix[i] += echo[i] * wet >> 8
		}
	}
	if len(mix) > 10*SoundRate {
		return nil, bad("the sound is longer than 10 seconds")
	}
	out := make([]int16, len(mix))
	for i, v := range mix {
		out[i] = softLimit(v * gain >> 8)
	}
	return out, nil
}

// softLimit fits mixed samples into 16 bits: values within 75% of full scale are unchanged, and the excess e
// above that becomes e·R/(e + R) (the same as in the mixer).
func softLimit(x int64) int16 {
	const knee, r = 24576, 32767 - 24576
	a := x
	if a < 0 {
		a = -a
	}
	if a <= knee {
		return int16(x)
	}
	e := min(a-knee, 1<<30)
	y := knee + e*r/(e+r)
	if x < 0 {
		y = -y
	}
	return int16(y)
}

// renderLayer synthesizes one layer (without its start time).
func renderLayer(p sfxLayer) ([]int64, error) {
	wave, ok := waveNames[p.Wave]
	if !ok {
		return nil, fmt.Errorf("wave %q must be square, triangle, saw, sine or noise", p.Wave)
	}
	if p.Freq < 20 || p.Freq > 10000 {
		return nil, fmt.Errorf("freq must be 20..10000 Hz")
	}
	freqEnd := p.Freq
	if p.FreqEnd != nil {
		freqEnd = *p.FreqEnd
	}
	if freqEnd < 20 || freqEnd > 10000 {
		return nil, fmt.Errorf("freq_end must be 20..10000 Hz")
	}
	duty, vol := 0.5, 0.8
	if p.Duty != nil {
		duty = *p.Duty
	}
	if p.Volume != nil {
		vol = *p.Volume
	}
	for _, v := range []struct {
		name        string
		got, lo, hi float64
		what        string
	}{
		{"duty", duty, 0.05, 0.95, ""},
		{"volume", vol, 0, 1, ""},
		{"vibrato_depth", p.VibratoDepth, 0, 0.5, ", a part of the frequency: 0.06 is about a semitone up and down"},
		{"vibrato_hz", p.VibratoHz, 0, 50, ""},
	} {
		if v.got < v.lo || v.got > v.hi {
			return nil, fmt.Errorf("%s is %g, but must be %g..%g%s", v.name, v.got, v.lo, v.hi, v.what)
		}
	}
	if p.Attack < 0 || p.Sustain < 0 || p.Decay < 0 || p.Attack+p.Sustain+p.Decay > 10 || p.Attack+p.Sustain+p.Decay <= 0 {
		return nil, fmt.Errorf("attack, sustain and decay are seconds, at least one positive, 10 s in total at most")
	}
	if p.Slide != "" && p.Slide != "linear" && p.Slide != "fast" {
		return nil, fmt.Errorf("slide must be linear or fast")
	}
	if p.DecayCurve != "" && p.DecayCurve != "linear" && p.DecayCurve != "smooth" {
		return nil, fmt.Errorf("decay_curve must be linear or smooth")
	}
	if p.Detune < -100 || p.Detune > 100 {
		return nil, fmt.Errorf("detune must be -100..100 cents")
	}
	a, s, d := fixed(p.Attack, SoundRate), fixed(p.Sustain, SoundRate), fixed(p.Decay, SoundRate)
	n := a + s + d
	f0, f1 := fixed(p.Freq, 1000), fixed(freqEnd, 1000)
	depth := fixed(p.VibratoDepth, 65536)
	vibInc := uint32(uint64(fixed(p.VibratoHz, 1000)) * (1 << 32) / (SoundRate * 1000))
	volQ8 := fixed(vol, 256)
	o := newOsc(wave, uint32(fixed(duty, 65536)))
	var o2 *osc
	ratio := int64(65536)
	if p.Detune != 0 {
		o2 = newOsc(wave, uint32(fixed(duty, 65536)))
		o2.lfsr = 0x1D3B
		ratio = 65536 + fixed(p.Detune, 37.855) // linear approximation of 2^(cents/1200) within ±100 cents
	}
	var flt *svf
	if p.Filter != nil {
		var err error
		if flt, err = newSVF(*p.Filter); err != nil {
			return nil, err
		}
	}
	out := make([]int64, n)
	var vib uint32
	for i := int64(0); i < n; i++ {
		var f int64
		if p.Slide == "fast" {
			u := (n - i) * 65536 / n // 1 → 0
			f = f1 + (f0-f1)*(u*u>>16*u>>16)>>16
		} else {
			f = f0 + (f1-f0)*i/n
		}
		if depth != 0 {
			f = f * (65536 + depth*int64(sin4096(vib>>20))>>16) >> 16
			vib += vibInc
		}
		var env int64 = 65536
		switch {
		case i < a:
			env = i * 65536 / a
		case i >= a+s:
			env = (n - i) * 65536 / d
			if p.DecayCurve == "smooth" {
				env = env * env >> 16 * env >> 16
			}
		}
		v := int64(o.next(f))
		if o2 != nil {
			v = (v + int64(o2.next(f*ratio>>16))) / 2
		}
		if flt != nil {
			v = flt.next(v, i, n)
		}
		out[i] = v * env >> 16 * volQ8 >> 8
	}
	return out, nil
}

// svf is a state variable filter (the TPT structure by Zavalishin, stable while the cutoff changes) in fixed
// point.
type svf struct {
	kind              string
	c0, c1, k         int64 // cutoff (millihertz) and damping 1/Q (Q16)
	ic1, ic2          int64
	lastC, a1, a2, a3 int64
}

func newSVF(f sfxFilter) (*svf, error) {
	if f.Type != "lowpass" && f.Type != "highpass" && f.Type != "bandpass" {
		return nil, fmt.Errorf("filter type must be lowpass, highpass or bandpass")
	}
	end := f.Cutoff
	if f.CutoffEnd != nil {
		end = *f.CutoffEnd
	}
	q := 0.7
	if f.Q != nil {
		q = *f.Q
	}
	if f.Cutoff < 20 || f.Cutoff > 10000 || end < 20 || end > 10000 || q < 0.5 || q > 8 {
		return nil, fmt.Errorf("filter: cutoff and cutoff_end must be 20..10000 Hz, q 0.5..8")
	}
	return &svf{kind: f.Type, c0: fixed(f.Cutoff, 1000), c1: fixed(end, 1000), k: fixed(1/q, 65536), lastC: -1}, nil
}

// next filters sample i of n.
func (f *svf) next(x, i, n int64) int64 {
	c := f.c0 + (f.c1-f.c0)*i/n
	if c != f.lastC {
		// g = tan(π·fc/fs): with 4096 per turn, π·fc/fs is fc/fs·2048
		ang := uint32(c * 2048 / (SoundRate * 1000))
		ang = min(ang, 1000) // at most about 0.49 times the sample rate
		sn, cs := int64(sin4096(ang)), int64(sin4096(ang+1024))
		g := sn * 65536 / max(cs, 1)
		f.a1 = int64(1<<32) / (65536 + g*(g+f.k)>>16) // Q16
		f.a2 = g * f.a1 >> 16
		f.a3 = g * f.a2 >> 16
		f.lastC = c
	}
	v3 := x - f.ic2
	v1 := (f.a1*f.ic1 + f.a2*v3) >> 16
	v2 := f.ic2 + (f.a2*f.ic1+f.a3*v3)>>16
	f.ic1 = 2*v1 - f.ic1
	f.ic2 = 2*v2 - f.ic2
	switch f.kind {
	case "lowpass":
		return v2
	case "highpass":
		return x - f.k*v1>>16 - v2
	default:
		return v1
	}
}
