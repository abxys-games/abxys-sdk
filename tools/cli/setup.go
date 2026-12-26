package main

// gw setup：把做游戏要的编译器等下载到用户目录（docs/creators.md 的“装环境是一条命令”）。
// 包由 tools/make-setup-kits.py 制作，摘要在 kits.json 里，跟着 gw 的版本走。不用管理员权限，不动系统。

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

// kit 是一个依赖包：解开后是 ToolsDir 下的一个目录 Name。
type kit struct {
	Name     string `json:"name"`
	File     string `json:"file"`
	SHA256   string `json:"sha256"`
	Size     int64  `json:"size"`
	Unpacked int64  `json:"unpacked"`
}

// kitURLs 是放依赖包的地方：第二个是香港的下载镜像，内容相同，在大陆快得多。
var kitURLs = []string{"https://abxys.com/download", "https://dl-hk.abxys.com:8443/download"}

type setupResult struct {
	ToolsDir   string       `json:"tools_dir"`
	Installed  []string     `json:"installed"`  // 这次装的
	Downloaded int64        `json:"downloaded"` // 下载的字节数
	Doctor     doctorResult `json:"doctor"`     // 装完再检查一遍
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
			if c.Fix == "run 'gw setup'" { // 刚装过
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

// neededKits 列出还缺的包：aarch64-none-elf、arm-none-eabi（两种架构的游戏）、desktop（桌面运行环境要的）、video（编码演示视频）。
func neededKits() []string {
	var need []string
	for _, triple := range []string{"aarch64-none-elf", "arm-none-eabi"} {
		if checkDeviceGCC(triple).Status != "ok" {
			need = append(need, triple)
		}
	}
	// macOS 的编译器是系统的命令行工具，包里只有 SDL3。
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
		Fix: "use a Mac with an Apple chip, Linux on x86_64 or arm64, or Windows with WSL2"}
}

type setup struct {
	tools string
	urls  []string // 第一次下载时按快慢排好
	raced bool
	pause time.Duration // 重试前等多久：第一次一倍，第二次两倍，以后三倍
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
	// 先解到旁边再改名：中断了不会留下半套。
	tmp, err := os.MkdirTemp(s.tools, "setup-")
	if err != nil {
		return io(err)
	}
	defer os.RemoveAll(tmp)
	if err := unpackKit(archive, tmp); err != nil {
		return io(err)
	}
	dest := filepath.Join(s.tools, k.Name)
	if err := os.RemoveAll(dest); err != nil { // 在、但是用不了的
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

// race 从每个地址各取开头的一小段，按先取完的排。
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

// download 下载一个包并核对摘要，返回它的路径。断了从断点接着下，一个地址不行换另一个。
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
		os.Remove(path) // 内容不对：从头来
		last = errors.New("the downloaded file is damaged")
		if err != nil {
			last = err
		}
	}
	return "", &problem{Code: "setup.download", Message: fmt.Sprintf("cannot download %s: %v", k.File, last),
		Fix: "check the network and run 'gw setup' again; it continues where it stopped"}
}

// stall 是多久没收到数据就当作断了。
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
	case http.StatusOK: // 从头给的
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

// unpackKit 把 .tar.bz2 解到 dir。包的摘要核对过，这里仍不许写到 dir 外面。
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
			// 前面的名字都由 root 建，不会是指向外面的链接。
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

// ccProbe 是试编译器的小程序：不带参数时正常退出，带参数时在堆上越界写一个字节。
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

// probeHostCC 真的编译、运行一次：有的编译器装得不全（没有 libasan），有的会悄悄忽略越界检查，只看版本发现不了。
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
	// 几次：旧的 ASan 和新内核的地址随机化合不来，时好时坏。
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
