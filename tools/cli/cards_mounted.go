package main

// Cards on macOS and Linux: the system has already mounted the card as a directory, so files are read and
// written directly.

import (
	"bytes"
	"errors"
	"io"
	"os"
	"path/filepath"
	"strings"
)

// mountedFiles is a card mounted at dir. ejectWith holds the commands to eject it, tried in order until one
// succeeds.
type mountedFiles struct {
	dir       string
	ejectWith [][]string
}

// find converts a path on the card to a path on this computer, ignoring case (on FAT, System and system are the
// same). It returns an empty string if there is none.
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
		// On a FAT card macOS adds a companion file starting with ._ to a new file; the handheld has no use for
		// it.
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
