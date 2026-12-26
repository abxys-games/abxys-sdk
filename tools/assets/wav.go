package assets

import (
	"encoding/binary"
	"fmt"
)

// parseWAV 读 PCM WAV（8 位或 16 位，单声道或立体声，任意采样率），混成单声道并重采样到 22050Hz。
func parseWAV(file string, data []byte) ([]int16, error) {
	bad := func(msg string) error { return &Error{file, 0, msg} }
	if len(data) < 12 || string(data[0:4]) != "RIFF" || string(data[8:12]) != "WAVE" {
		return nil, bad("not a WAV file")
	}
	var channels, bits, format uint16
	var rate uint32
	var pcm []byte
	for off := 12; off+8 <= len(data); {
		id, size := string(data[off:off+4]), int(binary.LittleEndian.Uint32(data[off+4:]))
		body := off + 8
		if size < 0 || body+size > len(data) {
			return nil, bad("truncated chunk " + id)
		}
		switch id {
		case "fmt ":
			if size < 16 {
				return nil, bad("short fmt chunk")
			}
			format = binary.LittleEndian.Uint16(data[body:])
			channels = binary.LittleEndian.Uint16(data[body+2:])
			rate = binary.LittleEndian.Uint32(data[body+4:])
			bits = binary.LittleEndian.Uint16(data[body+14:])
		case "data":
			pcm = data[body : body+size]
		}
		off = body + size + size%2
	}
	if format != 1 || (bits != 8 && bits != 16) || (channels != 1 && channels != 2) || rate < 4000 || rate > 192000 {
		return nil, bad(fmt.Sprintf("unsupported WAV: format %d, %d bits, %d channels, %d Hz (need PCM, 8 or 16 bits, mono or stereo)",
			format, bits, channels, rate))
	}
	if pcm == nil {
		return nil, bad("no data chunk")
	}
	frame := int(bits/8) * int(channels)
	n := len(pcm) / frame
	mono := make([]int32, n)
	for i := range n {
		var sum int32
		for c := range int(channels) {
			p := i*frame + c*int(bits/8)
			if bits == 8 {
				sum += (int32(pcm[p]) - 128) << 8
			} else {
				sum += int32(int16(binary.LittleEndian.Uint16(pcm[p:])))
			}
		}
		mono[i] = sum / int32(channels)
	}
	if n > int(rate)*60 {
		return nil, bad("longer than 60 seconds")
	}
	// 线性插值重采样到 22050Hz。
	outN := int(int64(n) * SoundRate / int64(rate))
	out := make([]int16, outN)
	for i := range outN {
		pos := int64(i) * int64(rate) // 以 1/22050 秒为单位的源位置
		idx, frac := pos/SoundRate, pos%SoundRate
		a := int64(mono[idx])
		b := a
		if idx+1 < int64(n) {
			b = int64(mono[idx+1])
		}
		out[i] = int16(a + (b-a)*frac/SoundRate)
	}
	return out, nil
}
