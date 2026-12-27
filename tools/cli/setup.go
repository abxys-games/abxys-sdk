package main

// gw setup downloads the compilers and other tools needed to make games into the user's directory
// (docs/creators.md). The packages are built by tools/make-setup-kits.py, and their digests are in kits.json,
// which goes with the version of gw. It needs no administrator rights and does not change the system.

import (
	"archive/tar"
	"compress/bzip2"
	"context"
	"crypto/sha256"
	_ "embed"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync"
	"time"

	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

//go:embed kits.json
var kitsJSON []byte

// kit is one package of dependencies. It is unpacked into a directory called Name under ToolsDir.
type kit struct {
	Name     string `json:"name"`
	File     string `json:"file"`
	SHA256   string `json:"sha256"`
	Size     int64  `json:"size"`
	Unpacked int64  `json:"unpacked"`
}

// kitURLs are the places that hold the packages. The second one is a download mirror in Hong Kong with the same
// content, much faster from mainland China.
var kitURLs = []string{"https://abxys.com/download", "https://dl-hk.abxys.com:8443/download"}

type setupResult struct {
	ToolsDir   string       `json:"tools_dir"`
	Installed  []string     `json:"installed"`  // installed by this run
	Downloaded int64        `json:"downloaded"` // number of bytes downloaded
	Doctor     doctorResult `json:"doctor"`     // checked again after the installation
}

func cmdSetup(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("setup")
	from := fs.String("from", "", "get the packages from this URL instead of ABXYS")
	if _, code, done := parseArgs(fs, "setup", args, 0, stdout, stderr); done {
		return code
	}
	out := newOutput("setup")
	res := &setupResult{ToolsDir: toolchain.ToolsDir(), Installed: []string{}}
	out.Result = res
	s := &setup{tools: res.ToolsDir, urls: kitURLs, pause: time.Second, log: stderr}
	if *from != "" {
		s.urls = []string{strings.TrimRight(*from, "/")}
	}
	for _, need := range neededKits() {
		k, p := findKit(need)
		if p == nil {
			p = s.install(k)
		}
		if p != nil {
			out.fail(exitFailed, *p)
			break
		}
		res.Installed = append(res.Installed, k.Name)
		res.Downloaded += k.Size
	}
	res.Doctor = runDoctor(false)
	if out.OK {
		for i := range res.Doctor.Checks {
			c := &res.Doctor.Checks[i]
			if c.Fix == "run 'gw setup'" { // it was just installed
				c.Fix = "send the output of 'gw doctor --json' to support@abxys.com"
			}
			if c.Status != "ok" {
				out.fail(exitFailed, problem{Code: c.code, Message: c.Name + ": " + c.Message, Fix: c.Fix})
			}
		}
	}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
		printDoctor(w, res.Doctor)
		if out.OK {
			fmt.Fprintln(w, "Everything needed to make games is installed. Start one with 'gw new NAME'.")
		}
	})
}

// neededKits lists the packages that are still missing: aarch64-none-elf and arm-none-eabi (games for the two
// architectures), desktop (needed by the desktop runtime) and video (encoding the demo video).
func neededKits() []string {
	var need []string
	for _, triple := range []string{"aarch64-none-elf", "arm-none-eabi"} {
		if checkDeviceGCC(triple).Status != "ok" {
			need = append(need, triple)
		}
	}
	// On macOS the compiler is the command line tools of the system, and the package has only SDL3.
	if checkSDL3().Status != "ok" || runtime.GOOS == "linux" && checkHostCC().Status != "ok" {
		need = append(need, "desktop")
	}
	if checkFFmpeg().Status != "ok" {
		need = append(need, "video")
	}
	return need
}

func findKit(need string) (*kit, *problem) {
	var kits map[string]*kit
	if err := json.Unmarshal(kitsJSON, &kits); err != nil {
		return nil, &problem{Code: "internal.kits", Message: err.Error()}
	}
	host := runtime.GOOS + "/" + runtime.GOARCH
	if k := kits[host+" "+need]; k != nil {
		return k, nil
	}
	return nil, &problem{Code: "setup.unsupported", Message: "there are no packages for " + host,
		Fix: "use a Mac, Linux on x86_64 or arm64, or Windows with WSL2"}
}

type setup struct {
	tools string
	urls  []string // sorted by speed at the first download
	raced bool
	pause time.Duration // wait before trying again: once this long the first time, twice the second time, three times after that
	log   io.Writer
}

func (s *setup) install(k *kit) *problem {
	io := func(err error) *problem {
		return &problem{Code: "setup.io", Message: fmt.Sprintf("cannot install %s: %v", k.Name, err),
			Fix: fmt.Sprintf("make sure %s is writable and has %d MB free, then run 'gw setup' again", s.tools, (k.Size+k.Unpacked)/1e6+50)}
	}
	if err := os.MkdirAll(s.tools, 0o755); err != nil {
		return io(err)
	}
	fmt.Fprintf(s.log, "downloading %s (%.1f MB)\n", k.Name, float64(k.Size)/1e6)
	archive, p := s.download(k)
	if p != nil {
		return p
	}
	defer os.Remove(archive)
	// Unpack next to the destination first and then rename, so that an interruption does not leave half a
	// package.
	tmp, err := os.MkdirTemp(s.tools, "setup-")
	if err != nil {
		return io(err)
	}
	defer os.RemoveAll(tmp)
	if err := unpackKit(archive, tmp); err != nil {
		return io(err)
	}
	dest := filepath.Join(s.tools, k.Name)
	if err := os.RemoveAll(dest); err != nil { // present but not usable
		return io(err)
	}
	if err := os.Chmod(tmp, 0o755); err != nil {
		return io(err)
	}
	if err := os.Rename(tmp, dest); err != nil {
		return io(err)
	}
	return nil
}

// race downloads a small piece from the start of the file from each address and puts the address that finishes
// first in front.
func (s *setup) race(k *kit) {
	if s.raced || len(s.urls) < 2 {
		return
	}
	s.raced = true
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	first := make(chan string, len(s.urls))
	var wg sync.WaitGroup
	for _, u := range s.urls {
		wg.Add(1)
		go func() {
			defer wg.Done()
			req, _ := http.NewRequestWithContext(ctx, "GET", u+"/"+k.File, nil)
			req.Header.Set("Range", "bytes=0-524287")
			resp, err := http.DefaultClient.Do(req)
			if err != nil {
				return
			}
			defer resp.Body.Close()
			if n, err := io.Copy(io.Discard, io.LimitReader(resp.Body, 512<<10)); err == nil && n > 0 && resp.StatusCode/100 == 2 {
				first <- u
			}
		}()
	}
	go func() { wg.Wait(); close(first) }()
	if u, ok := <-first; ok && u != s.urls[0] {
		s.urls = []string{u, s.urls[0]}
	}
}

// download downloads a package, verifies its digest and returns its path. After an interruption it continues
// where it stopped, and if one address fails it switches to the other.
func (s *setup) download(k *kit) (string, *problem) {
	s.race(k)
	path := filepath.Join(s.tools, k.File+".part")
	var last error
	for try := 0; try < 6; try++ {
		if try > 0 {
			fmt.Fprintf(s.log, "  %v; trying again\n", last)
			time.Sleep(s.pause * time.Duration(min(try, 3)))
		}
		if last = s.fetch(s.urls[try%len(s.urls)]+"/"+k.File, path, k); last != nil {
			continue
		}
		sum, err := fileSHA256(path)
		if err == nil && sum == k.SHA256 {
			return path, nil
		}
		os.Remove(path) // wrong content: start over
		last = errors.New("the downloaded file is damaged")
		if err != nil {
			last = err
		}
	}
	return "", &problem{Code: "setup.download", Message: fmt.Sprintf("cannot download %s: %v", k.File, last),
		Fix: "check the network and run 'gw setup' again; it continues where it stopped"}
}

// stall is how long without data counts as a broken connection.
const stall = 20 * time.Second

func (s *setup) fetch(url, path string, k *kit) error {
	f, err := os.OpenFile(path, os.O_CREATE|os.O_WRONLY, 0o644)
	if err != nil {
		return err
	}
	defer f.Close()
	have, err := f.Seek(0, io.SeekEnd)
	if err != nil {
		return err
	}
	if have == k.Size {
		return nil
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	watchdog := time.AfterFunc(stall, cancel)
	defer watchdog.Stop()
	req, err := http.NewRequestWithContext(ctx, "GET", url, nil)
	if err != nil {
		return err
	}
	if have > 0 && have < k.Size {
		req.Header.Set("Range", fmt.Sprintf("bytes=%d-", have))
	}
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	switch resp.StatusCode {
	case http.StatusPartialContent:
	case http.StatusOK: // sent from the beginning
		if err := f.Truncate(0); err != nil {
			return err
		}
		if have, err = f.Seek(0, io.SeekStart); err != nil {
			return err
		}
	default:
		return fmt.Errorf("HTTP %d from %s", resp.StatusCode, req.URL.Host)
	}
	buf := make([]byte, 128<<10)
	shown := time.Now()
	for have < k.Size {
		n, err := resp.Body.Read(buf)
		watchdog.Reset(stall)
		if _, werr := f.Write(buf[:n]); werr != nil {
			return werr
		}
		have += int64(n)
		if time.Since(shown) > 5*time.Second {
			shown = time.Now()
			fmt.Fprintf(s.log, "  %d%%\n", have*100/k.Size)
		}
		if err != nil && have < k.Size {
			if ctx.Err() != nil {
				err = errors.New("the connection stalled")
			}
			return err
		}
	}
	return nil
}

func fileSHA256(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	if _, err := io.Copy(h, f); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

// unpackKit unpacks a .tar.bz2 into dir. The digest of the package has been verified, but writing outside dir
// is still not allowed.
func unpackKit(archive, dir string) error {
	f, err := os.Open(archive)
	if err != nil {
		return err
	}
	defer f.Close()
	root, err := os.OpenRoot(dir)
	if err != nil {
		return err
	}
	defer root.Close()
	tr := tar.NewReader(bzip2.NewReader(f))
	for {
		h, err := tr.Next()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		switch h.Typeflag {
		case tar.TypeDir:
			err = root.Mkdir(filepath.Clean(h.Name), 0o755)
		case tar.TypeSymlink:
			if filepath.IsAbs(h.Linkname) || !filepath.IsLocal(filepath.Join(filepath.Dir(h.Name), h.Linkname)) {
				return fmt.Errorf("%s links to %s", h.Name, h.Linkname)
			}
			// All names before this one were created through root, so none of them is a link that points
			// outside.
			err = os.Symlink(h.Linkname, filepath.Join(dir, h.Name))
		case tar.TypeReg:
			var w *os.File
			if w, err = root.OpenFile(h.Name, os.O_CREATE|os.O_EXCL|os.O_WRONLY, h.FileInfo().Mode().Perm()); err != nil {
				return err
			}
			if _, err = io.Copy(w, tr); err != nil {
				w.Close()
				return err
			}
			err = w.Close()
		}
		if err != nil {
			return err
		}
	}
}

// ccProbe is a small program to try the compiler with: without arguments it exits normally, with arguments it
// writes one byte out of bounds on the heap.
const ccProbe = `#include <math.h>
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *p = malloc(8);
  void *q = p;
  (void)argv;
  if (p == NULL || sqrtf((float)argc * 4.0f) < 1.0f) return 2;
  ((volatile char *)q)[argc > 1 ? argc + 6 : 0] = 1;
  free(p);
  return 0;
}
`

// probeHostCC really compiles and runs a program: some compilers are incomplete (no libasan) and some silently
// skip the bounds checks, which the version alone does not show.
func probeHostCC() error {
	dir, err := os.MkdirTemp("", "gw-cc-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	src, bin := filepath.Join(dir, "probe.c"), filepath.Join(dir, "probe")
	if err := os.WriteFile(src, []byte(ccProbe), 0o644); err != nil {
		return err
	}
	if msg, err := exec.Command(hostCC(), append(append([]string{}, hostCFlags...), src, "-lm", "-o", bin)...).CombinedOutput(); err != nil {
		return fmt.Errorf("it cannot build a program with address checks: %s", strings.TrimSpace(string(msg)))
	}
	run := func(args ...string) error {
		ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
		defer cancel()
		cmd := exec.CommandContext(ctx, bin, args...)
		cmd.Env = hostEnv()
		return cmd.Run()
	}
	// Several times: an old ASan and the address randomization of a new kernel do not work together and fail
	// only some of the time.
	for range 4 {
		if err := run(); err != nil {
			return fmt.Errorf("programs built with address checks do not run (%w)", err)
		}
	}
	if run("x", "x") == nil {
		return errors.New("it does not catch writes past the end of an array")
	}
	return nil
}
