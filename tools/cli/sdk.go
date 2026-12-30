package main

import (
	"crypto/sha256"
	"embed"
	"encoding/hex"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"
	"time"

	"github.com/abxys-games/abxys-sdk"
	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

// sdkRoot unpacks the source embedded in gw into the tools directory (one directory per content hash, unpacked
// only once) and returns that directory.
func sdkRoot() (string, error) {
	h := sha256.New()
	files := map[string][]byte{}
	for _, set := range append([]embed.FS{gwgo.Sources}, gwgo.ExtraSources...) {
		err := fs.WalkDir(set, ".", func(p string, d fs.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return err
			}
			data, err := set.ReadFile(p)
			if err != nil {
				return err
			}
			fmt.Fprintf(h, "%s\x00%d\x00", p, len(data))
			h.Write(data)
			files[p] = data
			return nil
		})
		if err != nil {
			return "", err
		}
	}
	base := toolchain.ToolsDir()
	if base == "" {
		base = os.TempDir()
	}
	dir := filepath.Join(base, "sdk", Version+"-"+hex.EncodeToString(h.Sum(nil))[:12])
	if used, err := os.Stat(filepath.Join(dir, ".complete")); err == nil {
		if now := time.Now(); now.Sub(used.ModTime()) > time.Hour {
			_ = os.Chtimes(filepath.Join(dir, ".complete"), now, now)
		}
		return dir, nil
	}
	pruneSDKs(filepath.Dir(dir), time.Now().Add(-sdkKeep))
	if err := os.MkdirAll(filepath.Dir(dir), 0o755); err != nil {
		return "", err
	}
	tmp, err := os.MkdirTemp(filepath.Dir(dir), "tmp-")
	if err != nil {
		return "", err
	}
	for p, data := range files {
		dst := filepath.Join(tmp, filepath.FromSlash(p))
		if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
			return "", err
		}
		if err := os.WriteFile(dst, data, 0o644); err != nil {
			return "", err
		}
	}
	if err := os.WriteFile(filepath.Join(tmp, ".complete"), nil, 0o644); err != nil {
		return "", err
	}
	if err := os.Rename(tmp, dir); err != nil {
		os.RemoveAll(tmp)
		// Another gw process may have just unpacked the same content.
		if _, statErr := os.Stat(filepath.Join(dir, ".complete")); statErr != nil {
			return "", err
		}
	}
	return dir, nil
}

// sdkKeep is how long an unpacked source tree stays after its last use. A tree that is needed again is unpacked again.
const sdkKeep = 24 * time.Hour

// pruneSDKs deletes the trees in base (one per gw build, about 50 MB each) that were last used before the given time.
// The time of .complete is the time of the last use; a tree without it was never finished.
func pruneSDKs(base string, before time.Time) {
	entries, _ := os.ReadDir(base)
	for _, e := range entries {
		dir := filepath.Join(base, e.Name())
		used, err := os.Stat(filepath.Join(dir, ".complete"))
		if err != nil {
			used, err = os.Stat(dir)
		}
		if err != nil || !e.IsDir() || !used.ModTime().Before(before) {
			continue
		}
		// Rename first, so that another gw never finds half a tree.
		old := filepath.Join(base, "old-"+e.Name())
		if os.Rename(dir, old) == nil {
			_ = os.RemoveAll(old)
		}
	}
}
