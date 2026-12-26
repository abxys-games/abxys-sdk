// Package assets 把游戏素材编译成 sdk/include/gw/gwa.h 定义的二进制资源。
// 只用整数运算，同一份输入在任何平台上的输出逐字节相同。
package assets

import (
	"encoding/binary"
	"errors"
)

// 与 gwa.h 一致。
const (
	SoundRate  = 22050
	SoundBlock = 256
	SoundSFX   = 1
	SoundMusic = 2

	soundMagic      = 0x4E535747 // "GWSN"
	soundHeaderSize = 16
	blockHeaderSize = 4
)

// IMA ADPCM 标准的步长表和索引调整表，与 sdk/src/core/gw_adpcm.c 一致。
var stepTable = [89]int32{
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
	73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
	449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
	9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
	32767,
}

var indexTable = [8]int32{-1, -1, -1, -1, 2, 4, 6, 8}

type adpcmState struct {
	pred, index int32
}

func (s *adpcmState) decode(n byte) int16 {
	step := stepTable[s.index]
	diff := step >> 3
	if n&1 != 0 {
		diff += step >> 2
	}
	if n&2 != 0 {
		diff += step >> 1
	}
	if n&4 != 0 {
		diff += step
	}
	if n&8 != 0 {
		s.pred -= diff
	} else {
		s.pred += diff
	}
	s.pred = min(max(s.pred, -32768), 32767)
	s.index = min(max(s.index+indexTable[n&7], 0), 88)
	return int16(s.pred)
}

func (s *adpcmState) encode(sample int16) byte {
	step := stepTable[s.index]
	diff := int32(sample) - s.pred
	var n byte
	if diff < 0 {
		n = 8
		diff = -diff
	}
	if diff >= step {
		n |= 4
		diff -= step
	}
	if diff >= step>>1 {
		n |= 2
		diff -= step >> 1
	}
	if diff >= step>>2 {
		n |= 1
	}
	s.decode(n) // 与解码器保持同一个状态
	return n
}

// EncodeSound 把 22050Hz 单声道采样编码成 GWSN 声音资源。
func EncodeSound(samples []int16, kind uint16) []byte {
	return EncodeSoundLoop(samples, kind, 0)
}

// EncodeSoundLoop 同 EncodeSound，另在文件头里写上循环点：循环播放时播完后回到第 loopBlock 块（0 是从头）。
func EncodeSoundLoop(samples []int16, kind uint16, loopBlock int) []byte {
	out := make([]byte, soundHeaderSize, soundHeaderSize+len(samples)/2+len(samples)/500*4+8)
	binary.LittleEndian.PutUint16(out[14:], uint16(loopBlock))
	binary.LittleEndian.PutUint32(out[0:], soundMagic)
	binary.LittleEndian.PutUint32(out[4:], uint32(len(samples)))
	binary.LittleEndian.PutUint16(out[8:], SoundRate)
	binary.LittleEndian.PutUint16(out[10:], SoundBlock)
	binary.LittleEndian.PutUint16(out[12:], kind)
	per := (SoundBlock - blockHeaderSize) * 2
	var st adpcmState
	for start := 0; start < len(samples); start += per {
		block := samples[start:min(start+per, len(samples))]
		// 块头的预测值取本块第一个采样，步长索引沿用上一块。
		st.pred = int32(block[0])
		var hdr [blockHeaderSize]byte
		binary.LittleEndian.PutUint16(hdr[0:], uint16(block[0]))
		hdr[2] = byte(st.index)
		out = append(out, hdr[:]...)
		for i := 0; i < len(block); i += 2 {
			lo := st.encode(block[i])
			var hi byte
			if i+1 < len(block) {
				hi = st.encode(block[i+1])
			}
			out = append(out, lo|hi<<4)
		}
	}
	return out
}

// DecodeSound 解码 GWSN 声音资源，作为 C 解码器的参照。
func DecodeSound(data []byte) (samples []int16, kind uint16, err error) {
	if len(data) < soundHeaderSize || binary.LittleEndian.Uint32(data) != soundMagic {
		return nil, 0, errors.New("not a GWSN sound")
	}
	count := int(binary.LittleEndian.Uint32(data[4:]))
	bs := int(binary.LittleEndian.Uint16(data[10:]))
	kind = binary.LittleEndian.Uint16(data[12:])
	if bs < 8 || bs > SoundBlock || bs%2 != 0 {
		return nil, 0, errors.New("bad block size")
	}
	per := (bs - blockHeaderSize) * 2
	samples = make([]int16, 0, count)
	off := soundHeaderSize
	for len(samples) < count {
		n := min(per, count-len(samples))
		need := blockHeaderSize + (n+1)/2
		if off+need > len(data) {
			return nil, 0, errors.New("truncated sound data")
		}
		st := adpcmState{pred: int32(int16(binary.LittleEndian.Uint16(data[off:]))), index: min(int32(data[off+2]), 88)}
		for i := 0; i < n; i++ {
			b := data[off+blockHeaderSize+i/2]
			if i%2 == 1 {
				b >>= 4
			}
			samples = append(samples, st.decode(b&0x0F))
		}
		off += bs
	}
	return samples, kind, nil
}

// WAV 返回 16 位单声道 22050Hz 的 WAV 文件内容。
func WAV(samples []int16) []byte {
	out := make([]byte, 44+2*len(samples))
	copy(out[0:], "RIFF")
	binary.LittleEndian.PutUint32(out[4:], uint32(36+2*len(samples)))
	copy(out[8:], "WAVEfmt ")
	binary.LittleEndian.PutUint32(out[16:], 16)
	binary.LittleEndian.PutUint16(out[20:], 1) // PCM
	binary.LittleEndian.PutUint16(out[22:], 1) // 单声道
	binary.LittleEndian.PutUint32(out[24:], SoundRate)
	binary.LittleEndian.PutUint32(out[28:], SoundRate*2)
	binary.LittleEndian.PutUint16(out[32:], 2)
	binary.LittleEndian.PutUint16(out[34:], 16)
	copy(out[36:], "data")
	binary.LittleEndian.PutUint32(out[40:], uint32(2*len(samples)))
	for i, s := range samples {
		binary.LittleEndian.PutUint16(out[44+2*i:], uint16(s))
	}
	return out
}
