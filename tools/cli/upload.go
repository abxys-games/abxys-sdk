package main

// The uploads of gw preview and gw publish (docs/creator-api.md). Packages with digests and source archives go up
// first, in parts, and the request that follows names them by their content digest; everything else is in that
// request. When the connection breaks, only the parts that are missing go up again.

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"io"
	"mime/multipart"
	"net/http"
	"os"
	"path/filepath"
	"time"

	"github.com/abxys-games/abxys-sdk/tools/packager"
)

const (
	uploadPart    = 8 << 20          // the service only takes parts of this size; the last one is what is left
	uploadTimeout = 20 * time.Minute // for one request: a slow uplink sends some tens of KB per second
	uploadTries   = 3
)

// uploadPause is how long to wait before trying again, times the number of tries so far. Tests make it shorter.
var uploadPause = 2 * time.Second

// content is a file that goes up in parts.
type content struct {
	kind, id string // "package" or "source"; the id is only sent with a source, a package has it inside
	digest   string // how the service names it
	head     []byte // what the upload starts with: the head of the package, or the SHA-256 of every part
	body     []byte // what goes up in parts
	size     int    // of the file: a package also has a signature section, which does not go up
}

func packageContent(data []byte) (*content, error) {
	head, tail, err := packager.SplitDigests(data)
	if err != nil {
		return nil, err
	}
	digest, err := packager.ListSHA256(data)
	return &content{kind: "package", digest: digest, head: head, body: tail, size: len(data)}, err
}

func sourceContent(id string, data []byte) *content {
	k := &content{kind: "source", id: id, body: data, size: len(data)}
	for n := 1; n <= k.parts(); n++ {
		sum := sha256.Sum256(k.part(n))
		k.head = append(k.head, sum[:]...)
	}
	sum := sha256.Sum256(k.head)
	k.digest = hex.EncodeToString(sum[:])
	return k
}

func (k *content) parts() int { return (len(k.body) + uploadPart - 1) / uploadPart }

func (k *content) part(n int) []byte {
	return k.body[(n-1)*uploadPart : min(n*uploadPart, len(k.body))]
}

// again sends a request and sends it again when the connection breaks or the service is not there for a moment.
// All the requests of an upload in parts can be repeated.
func (c *siteClient) again(method, path string, body []byte, r *uploadReply, stderr io.Writer) (int, *problem) {
	for try := 1; ; try++ {
		*r = uploadReply{}
		st, err := c.send(method, path, "application/octet-stream", body, r)
		if err == nil && (st < 500 || r.Error != "") {
			return st, nil
		}
		if try == uploadTries {
			if err == nil {
				return st, nil
			}
			p := offline(err)
			return 0, &p
		}
		if err == nil {
			err = fmt.Errorf("HTTP %d", st)
		}
		fmt.Fprintf(stderr, "the upload was interrupted (%v), trying again...\n", err)
		time.Sleep(time.Duration(try) * uploadPause)
	}
}

type uploadReply struct {
	uploadError
	Upload  string `json:"upload"` // empty when the service still has this content
	Digest  string `json:"digest"`
	Missing []int  `json:"missing"`
}

// upload sends the parts that the service does not have yet. Like post it returns the status and sets e.
func (k *content) upload(c *siteClient, e *uploadError, stderr io.Writer) (int, *problem) {
	start := fmt.Sprintf("/api/device/uploads?kind=%s&size=%d", k.kind, k.size)
	if k.id != "" {
		start += "&id=" + k.id // an id has only letters, digits, '.', '-' and '_'
	}
	name := map[string]string{"package": "the game", "source": "the source"}[k.kind]
	for round := 1; ; round++ {
		var r uploadReply
		st, p := c.again("POST", start, k.head, &r, stderr)
		if p != nil || st != http.StatusOK {
			*e = r.uploadError
			return st, p
		}
		if r.Digest != k.digest {
			p := unexpected("the upload", st, "digest")
			return 0, &p
		}
		if r.Upload == "" {
			return st, nil
		}
		path, missing := "/api/device/uploads/"+r.Upload, r.Missing
		for i, n := range missing {
			if n < 1 || n > k.parts() {
				p := unexpected("the upload", st, "missing")
				return 0, &p
			}
			fmt.Fprintf(stderr, "uploading %s: part %d of %d (%.1f MB)...\n", name, k.parts()-len(missing)+i+1, k.parts(), float64(len(k.part(n)))/1e6)
			if st, p = c.again("PUT", fmt.Sprintf("%s/%d", path, n), k.part(n), &r, stderr); p != nil || st != http.StatusNoContent {
				break
			}
		}
		if p == nil && (st == http.StatusNoContent || len(missing) == 0) {
			if st, p = c.again("POST", path, nil, &r, stderr); p == nil && st == http.StatusOK {
				return st, nil
			}
		}
		// Damaged on the way, or the service dropped what it had: start again, which only sends what is missing.
		lost := r.Error == "no_upload" || r.Error == "not_complete" || r.Error == "bad_part"
		if p != nil || !lost || round == uploadTries {
			*e = r.uploadError
			return st, p
		}
	}
}

// uploadForm is the multipart body to upload, and the contents it names. Errors on the way are kept and reported
// by post.
type uploadForm struct {
	buf      bytes.Buffer
	w        *multipart.Writer
	contents []*content
	err      error
}

func newUploadForm() *uploadForm {
	f := &uploadForm{}
	f.w = multipart.NewWriter(&f.buf)
	return f
}

func (f *uploadForm) fail(err error) {
	if err != nil && f.err == nil {
		f.err = err
	}
}

func (f *uploadForm) file(field, path string) {
	data, err := os.ReadFile(path)
	f.fail(err)
	f.data(field, filepath.Base(path), data)
}

// data is like file, but with the content given directly.
func (f *uploadForm) data(field, name string, data []byte) {
	part, err := f.w.CreateFormFile(field, name)
	if err == nil {
		_, err = part.Write(data)
	}
	f.fail(err)
}

func (f *uploadForm) field(name, value string) { f.fail(f.w.WriteField(name, value)) }

// pack adds a package: one with digests goes up in parts, any other in the form.
func (f *uploadForm) pack(field, path string) {
	data, err := os.ReadFile(path)
	f.fail(err)
	if !packager.HasDigests(data) {
		f.data(field, filepath.Base(path), data)
		return
	}
	k, err := packageContent(data)
	if err != nil {
		f.fail(err)
		return
	}
	f.content(field, k)
}

func (f *uploadForm) content(field string, k *content) {
	f.contents = append(f.contents, k)
	f.field(field, k.digest)
}

// post uploads the contents and then the form, and tries two more times if the connection breaks. result is the
// response and e is the error in it, cleared before each try.
func (f *uploadForm) post(c *siteClient, path string, result any, e *uploadError, stderr io.Writer) (int, *problem) {
	f.fail(f.w.Close())
	if f.err != nil {
		return 0, &problem{Code: "internal.io", Message: f.err.Error()}
	}
	c.http.Timeout = uploadTimeout
	for round := 1; ; round++ {
		for _, k := range f.contents {
			if st, p := k.upload(c, e, stderr); p != nil || st != http.StatusOK {
				return st, p
			}
		}
		st, p := f.send(c, path, result, e, stderr)
		// The service keeps a content that nothing uses for a day only, and may drop it earlier to make room.
		if p != nil || e.Error != "no_content" || round == uploadTries {
			return st, p
		}
	}
}

func (f *uploadForm) send(c *siteClient, path string, result any, e *uploadError, stderr io.Writer) (int, *problem) {
	if n := float64(f.buf.Len()); n >= 1e5 {
		fmt.Fprintf(stderr, "uploading %.1f MB...\n", n/1e6)
	} else {
		fmt.Fprintf(stderr, "uploading %.0f KB...\n", max(n/1e3, 1))
	}
	for try := 1; ; try++ {
		*e = uploadError{}
		st, err := c.send("POST", path, f.w.FormDataContentType(), f.buf.Bytes(), result)
		if err == nil {
			return st, nil
		}
		if try == uploadTries {
			p := offline(err)
			return 0, &p
		}
		fmt.Fprintf(stderr, "the upload was interrupted (%v), trying again...\n", err)
		time.Sleep(time.Duration(try) * uploadPause)
	}
}
