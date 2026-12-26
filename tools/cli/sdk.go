package main

import (
	"crypto/sha256"
	"embed"
	"encoding/hex"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"

	"github.com/abxys-games/abxys-sdk"
	"github.com/abxys-games/abxys-sdk/internal/toolchain"
)

// sdkRoot 把嵌在 gw 里的源码解到工具目录下（按内容哈希分目录，只解一次），返回该目录。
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
	if _, err := os.Stat(filepath.Join(dir, ".complete")); err == nil {
		return dir, nil
	}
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
		// 另一个 gw 进程可能刚解好同一份。
		if _, statErr := os.Stat(filepath.Join(dir, ".complete")); statErr != nil {
			return "", err
		}
	}
	return dir, nil
}
