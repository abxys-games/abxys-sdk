package main

import (
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"syscall"
)

var volumeUUID = regexp.MustCompile(`<key>VolumeUUID</key>\s*<string>([^<]+)</string>`)

// systemVolumes 列出 /Volumes 里的卡。只排除 Mac 自己的文件系统和网络盘：FAT、exFAT 在不同的 macOS 上名字不一样。
func systemVolumes() ([]volume, error) {
	entries, err := os.ReadDir("/Volumes")
	if err != nil {
		return nil, err
	}
	var vols []volume
	for _, e := range entries {
		dir := filepath.Join("/Volumes", e.Name())
		var st syscall.Statfs_t
		if e.Type()&os.ModeSymlink != 0 || syscall.Statfs(dir, &st) != nil {
			continue
		}
		name := make([]byte, 0, len(st.Fstypename))
		for _, c := range st.Fstypename {
			if c == 0 {
				break
			}
			name = append(name, byte(c))
		}
		if slices.Contains([]string{"apfs", "hfs", "smbfs", "afpfs", "nfs", "webdav", "autofs", "devfs", "cd9660", "udf", "ntfs"}, string(name)) {
			continue
		}
		serial := ""
		if info, err := runQuiet("diskutil", "info", "-plist", dir); err == nil {
			if m := volumeUUID.FindSubmatch(info); m != nil {
				serial = string(m[1])
			}
		}
		vols = append(vols, volume{Path: dir, Label: e.Name(), Serial: serial,
			Size: st.Blocks * uint64(st.Bsize), Free: st.Bavail * uint64(st.Bsize),
			files: &mountedFiles{dir: dir, ejectWith: [][]string{{"diskutil", "eject", dir}}}})
	}
	return vols, nil
}
