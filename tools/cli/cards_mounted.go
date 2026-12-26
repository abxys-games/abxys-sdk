package main

// macOS 和 Linux 上的卡：系统已经把它挂成一个目录，直接读写文件。

import (
	"bytes"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
)

// mountedFiles 是挂在 dir 的卡；ejectWith 是弹出它的命令，依次试，成功一条就行。
type mountedFiles struct {
	dir       string
	ejectWith [][]string
}

// find 把卡上的路径换成这台电脑上的路径，不分大小写（FAT 上 System 和 system 是同一个）。没有时返回空。
func (f *mountedFiles) find(path string) string {
	at := f.dir
	for _, part := range strings.Split(path, "/") {
		if next := filepath.Join(at, part); exists(next) {
			at = next
			continue
		}
		entries, err := os.ReadDir(at)
		if err != nil {
			return ""
		}
		next := ""
		for _, e := range entries {
			if strings.EqualFold(e.Name(), part) {
				next = filepath.Join(at, e.Name())
			}
		}
		if next == "" {
			return ""
		}
		at = next
	}
	return at
}

func exists(path string) bool {
	_, err := os.Lstat(path)
	return err == nil
}

func (f *mountedFiles) has(path string) bool { return f.find(path) != "" }

func (f *mountedFiles) read(path string) []byte {
	p := f.find(path)
	if p == "" {
		return nil
	}
	data, err := os.ReadFile(p)
	if err != nil {
		return nil
	}
	return data
}

func (f *mountedFiles) put(path string, data []byte) (err error) {
	dir, name := filepath.Split(path)
	at := f.dir
	for _, part := range strings.Split(strings.Trim(dir, "/"), "/") {
		have := (&mountedFiles{dir: at}).find(part)
		if have == "" {
			have = filepath.Join(at, part)
			if err := os.Mkdir(have, 0o755); err != nil {
				return err
			}
		}
		at = have
	}
	dst, tmp := filepath.Join(at, name), filepath.Join(at, name+".new")
	defer func() {
		if err != nil {
			os.Remove(tmp)
		}
		// macOS 会在 FAT 卡上给新文件配一个 ._ 开头的附属文件，掌机用不上。
		for _, p := range []string{dst, tmp} {
			os.Remove(filepath.Join(at, "._"+filepath.Base(p)))
		}
	}()
	w, err := os.Create(tmp)
	if err != nil {
		return err
	}
	_, err = io.Copy(w, bytes.NewReader(data))
	err = errors.Join(err, w.Sync(), w.Close())
	if err != nil {
		return err
	}
	if back, err := os.ReadFile(tmp); err != nil || !bytes.Equal(back, data) {
		return errors.Join(errors.New("the card did not keep what was written to it"), err)
	}
	if err := os.Rename(tmp, dst); err != nil {
		return err
	}
	if d, err := os.Open(at); err == nil {
		_ = d.Sync()
		d.Close()
	}
	return nil
}

func (f *mountedFiles) eject() bool {
	for _, args := range f.ejectWith {
		if _, err := runQuiet(args...); err == nil {
			return true
		}
	}
	return false
}
