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

// gw run --headless --record saves the picture and sound of a stretch of play as raw data, to be encoded as a
// demo video. The picture has the pixels of the device screen (as in screenshots), 4 bytes per pixel,
// little-endian 0x00RRGGBB (bgr0 in ffmpeg). The sound is the output of the mixer.

// recordSampleRate is the fixed sample rate of the mixer (AUDIO_RATE in firmware/services/audio.h).
const recordSampleRate = 22050

// maxRecordFrames limits how many frames can be recorded at once: one minute at 60 FPS, about 1.1 GB for a
// 320×240 picture.
const maxRecordFrames = 3600

type recordSpec struct {
	From int    `json:"from"`
	To   int    `json:"to"`
	Dir  string `json:"dir"`
	// The fields below are filled in after recording and also written to <Dir>/record.json.
	Frames int `json:"frames"`
	// DistinctFrames is the number of frames that differ from the one before (the first frame counts). It is 1
	// if the picture never changes: the game has no demo when it is idle.
	DistinctFrames int    `json:"distinct_frames"`
	Width          int    `json:"width"`
	Height         int    `json:"height"`
	FPS            int    `json:"fps"`
	SampleRate     int    `json:"sample_rate"`
	Video          string `json:"video"`
	PixelFormat    string `json:"pixel_format"` // pixel format by its ffmpeg name: bgr0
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

// finish counts the recorded frames and the distinct ones, and writes record.json.
func (r *recordSpec) finish(width, height, fps int) error {
	r.Width, r.Height, r.FPS, r.SampleRate = width, height, fps, recordSampleRate
	r.Video, r.PixelFormat, r.Audio = "video.bgr0", "bgr0", "audio.s16le"
	f, err := os.Open(filepath.Join(r.Dir, r.Video))
	if os.IsNotExist(err) {
		f = nil // the game exited before recording started: no frames were recorded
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
