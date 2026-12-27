package assets

import (
	"bytes"
	"compress/flate"
	"crypto/sha256"
	"fmt"
	"io"
	"sync"
)

// Compression of HD pixels (GWA_ENCODING_DEFLATE in sdk/include/gw/gwa.h, unpacked at run time by sdk/src/core/gw_inflate.c):
// green is subtracted from blue and red, each row picks a PNG filter, the four channels of a row are stored apart, and the
// result is deflated. Photo-like full-screen pictures shrink to a little over a fifth.
const (
	encodingRaw     = 0
	encodingDeflate = 1
	maxPackWidth    = 4096 // GWZ_MAX_WIDTH
)

func paeth(a, b, c byte) byte {
	p := int(a) + int(b) - int(c)
	pa, pb, pc := magnitude(p-int(a)), magnitude(p-int(b)), magnitude(p-int(c))
	if pa <= pb && pa <= pc {
		return a
	}
	if pb <= pc {
		return b
	}
	return c
}

func magnitude(x int) int {
	if x < 0 {
		return -x
	}
	return x
}

// predict returns the prediction for byte i under filter f; row is this row as far as it is known, prev the row above.
func predict(f byte, row, prev []byte, i int) byte {
	var a, c byte
	if i >= 4 {
		a, c = row[i-4], prev[i-4]
	}
	switch f {
	case 1:
		return a
	case 2:
		return prev[i]
	case 3:
		return byte((int(a) + int(prev[i])) / 2)
	case 4:
		return paeth(a, prev[i], c)
	}
	return 0
}

// packPixels compresses one variant (4 bytes per pixel, width pixels per row) and returns the encoding and the bytes to store.
// Pixels that would shrink by less than an eighth are stored as is: not worth the time to unpack.
func packPixels(px []byte, width int) (encoding byte, out []byte) {
	n := width * 4
	if width < 1 || width > maxPackWidth || len(px) == 0 || len(px)%n != 0 {
		return encodingRaw, px
	}
	sub := append([]byte(nil), px...)
	for i := 0; i < len(sub); i += 4 {
		sub[i] -= sub[i+1]
		sub[i+2] -= sub[i+1]
	}
	filters := make([]byte, 0, len(px)/n)
	body := make([]byte, 0, len(px))
	prev := make([]byte, n)
	var try [5][]byte
	for f := range try {
		try[f] = make([]byte, n)
	}
	for y := 0; y < len(sub); y += n {
		row := sub[y : y+n]
		best, sum := 0, -1
		for f := range try { // pick the smallest sum of absolute residuals
			s := 0
			for i := range row {
				v := row[i] - predict(byte(f), row, prev, i)
				try[f][i] = v
				s += magnitude(int(int8(v)))
			}
			if sum < 0 || s < sum {
				best, sum = f, s
			}
		}
		filters = append(filters, byte(best))
		for k := 0; k < 4; k++ {
			for i := k; i < n; i += 4 {
				body = append(body, try[best][i])
			}
		}
		prev = row
	}
	// Photo-like pictures look like noise once filtered, and Huffman coding alone makes them smaller; flat ones need matches.
	// Try both and keep the smaller. Higher levels are tens of times slower on noise and gain nothing.
	for _, level := range []int{flate.HuffmanOnly, 6} {
		buf := bytes.NewBuffer(append([]byte(nil), filters...))
		w, _ := flate.NewWriter(buf, level)
		w.Write(body)
		w.Close()
		if out == nil || buf.Len() < len(out) {
			out = buf.Bytes()
		}
	}
	if len(out) > len(px)-len(px)/8 {
		return encodingRaw, px
	}
	return encodingDeflate, out
}

type packKey struct {
	sum   [sha256.Size]byte
	width int
}
type packed struct {
	encoding byte
	data     []byte
}

var packCache sync.Map // assets are encoded two or three times per command (header, asset section); do not compress them again

func packPixelsOnce(px []byte, width int) (byte, []byte) {
	key := packKey{sha256.Sum256(px), width}
	if p, ok := packCache.Load(key); ok {
		return p.(packed).encoding, p.(packed).data
	}
	encoding, data := packPixels(px, width)
	packCache.Store(key, packed{encoding, data})
	return encoding, data
}

// unpackPixels reverses packPixels; size is the number of bytes once unpacked.
func unpackPixels(encoding byte, data []byte, width, size int) ([]byte, error) {
	switch encoding {
	case encodingRaw:
		if len(data) != size {
			return nil, fmt.Errorf("HD pixels are %d bytes, want %d", len(data), size)
		}
		return data, nil
	case encodingDeflate:
	default:
		return nil, fmt.Errorf("unknown HD pixel encoding %d", encoding)
	}
	n := width * 4
	if width < 1 || width > maxPackWidth || size < n || size%n != 0 || len(data) <= size/n {
		return nil, fmt.Errorf("bad compressed HD pixels")
	}
	rows := size / n
	body, err := io.ReadAll(io.LimitReader(flate.NewReader(bytes.NewReader(data[rows:])), int64(size)+1))
	if err != nil || len(body) != size {
		return nil, fmt.Errorf("compressed HD pixels do not unpack to %d bytes: %v", size, err)
	}
	out := make([]byte, size)
	prev := make([]byte, n)
	for y := 0; y < rows; y++ {
		if data[y] > 4 {
			return nil, fmt.Errorf("bad filter %d in compressed HD pixels", data[y])
		}
		row, in := out[y*n:(y+1)*n], body[y*n:]
		for i := range row {
			row[i] = in[i%4*width+i/4] + predict(data[y], row, prev, i)
		}
		prev = row
	}
	for i := 0; i < size; i += 4 {
		out[i] += out[i+1]
		out[i+2] += out[i+1]
	}
	return out, nil
}
