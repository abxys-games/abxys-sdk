package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"hash/fnv"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

// gw run --headless --record：录下一段画面和声音（原始数据），交给 ABXYS 的发布工具编码成演示视频。
// 画面是设备屏幕的像素数（同截图），每像素 4 字节、小端的 0x00RRGGBB（ffmpeg 的 bgr0）；声音是混音的输出。

// recordSampleRate 是混音固定的采样率（firmware/services/audio.h 的 AUDIO_RATE）。
const recordSampleRate = 22050

// maxRecordFrames 限制一次录多少帧：60 FPS 下一分钟，320×240 的画面约 1.1GB。
const maxRecordFrames = 3600

type recordSpec struct {
	From int    `json:"from"`
	To   int    `json:"to"`
	Dir  string `json:"dir"`
	// 下面的字段在录完后填写，也写进 <Dir>/record.json。
	Frames int `json:"frames"`
	// DistinctFrames 是和前一帧不同的帧数（第一帧算一个）。画面一直不变时是 1：游戏闲置时没有演示。
	DistinctFrames int    `json:"distinct_frames"`
	Width          int    `json:"width"`
	Height         int    `json:"height"`
	FPS            int    `json:"fps"`
	SampleRate     int    `json:"sample_rate"`
	Video          string `json:"video"`
	PixelFormat    string `json:"pixel_format"` // 画面的格式，用 ffmpeg 的名字：bgr0
	Audio          string `json:"audio"`
}

func parseRecord(v string) (*recordSpec, error) {
	bad := fmt.Errorf("--record wants FROM-TO:DIR, for example 600-1500:build/demo, got %q", v)
	rng, dir, ok := strings.Cut(v, ":")
	if !ok || dir == "" {
		return nil, bad
	}
	a, b, ok := strings.Cut(rng, "-")
	from, err1 := strconv.Atoi(a)
	to, err2 := strconv.Atoi(b)
	if !ok || err1 != nil || err2 != nil || from < 1 || to < from {
		return nil, bad
	}
	if to-from+1 > maxRecordFrames {
		return nil, fmt.Errorf("--record %s is %d frames, at most %d", rng, to-from+1, maxRecordFrames)
	}
	return &recordSpec{From: from, To: to, Dir: dir}, nil
}

// finish 数录下的帧和其中不同的画面，写 record.json。
func (r *recordSpec) finish(width, height, fps int) error {
	r.Width, r.Height, r.FPS, r.SampleRate = width, height, fps, recordSampleRate
	r.Video, r.PixelFormat, r.Audio = "video.bgr0", "bgr0", "audio.s16le"
	f, err := os.Open(filepath.Join(r.Dir, r.Video))
	if os.IsNotExist(err) {
		f = nil // 游戏在开始录之前就退出了：没有录到帧
	} else if err != nil {
		return err
	} else {
		defer f.Close()
	}
	frame := make([]byte, width*height*4)
	var prev uint64
	for in := bufio.NewReaderSize(readerOf(f), 1<<20); ; {
		if _, err := io.ReadFull(in, frame); err == io.EOF {
			break
		} else if err != nil {
			return fmt.Errorf("%s: %v", r.Video, err)
		}
		h := fnv.New64a()
		h.Write(frame)
		sum := h.Sum64()
		if r.Frames == 0 || sum != prev {
			r.DistinctFrames++
		}
		prev = sum
		r.Frames++
	}
	data, err := json.MarshalIndent(r, "", "  ")
	if err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(r.Dir, "record.json"), append(data, '\n'), 0o644)
}

func readerOf(f *os.File) io.Reader {
	if f == nil {
		return strings.NewReader("")
	}
	return f
}
