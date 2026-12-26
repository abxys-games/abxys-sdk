package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"syscall"
)

// systemVolumes 列出 Linux 上已经挂载的 FAT、exFAT 卡；WSL2 里看不到插在 Windows 上的卡，请 Windows 列。
func systemVolumes() ([]volume, error) {
	if inWSL() {
		return windowsVolumes(func(path string) (string, error) {
			out, err := runQuiet("wslpath", "-w", path)
			return strings.TrimSpace(string(out)), err
		})
	}
	data, err := os.ReadFile("/proc/self/mountinfo")
	if err != nil {
		return nil, err
	}
	var vols []volume
	for _, m := range parseMounts(string(data)) {
		var st syscall.Statfs_t
		if syscall.Statfs(m.dir, &st) != nil {
			continue
		}
		label := diskName("/dev/disk/by-label", m.device)
		if label == "" {
			label = filepath.Base(m.dir)
		}
		vols = append(vols, volume{Path: m.dir, Label: label, Serial: diskName("/dev/disk/by-uuid", m.device),
			Size: st.Blocks * uint64(st.Bsize), Free: st.Bavail * uint64(st.Bsize),
			files: &mountedFiles{dir: m.dir, ejectWith: [][]string{{"udisksctl", "unmount", "-b", m.device}, {"gio", "mount", "-u", m.dir}}}})
	}
	return vols, nil
}

func inWSL() bool {
	v, _ := os.ReadFile("/proc/version")
	return strings.Contains(strings.ToLower(string(v)), "microsoft")
}

type mount struct{ dir, device string }

// parseMounts 从 /proc/self/mountinfo 里挑出 FAT、exFAT 的挂载，不要引导分区。
func parseMounts(text string) []mount {
	var out []mount
	for _, line := range strings.Split(text, "\n") {
		left, right, ok := strings.Cut(line, " - ")
		f, g := strings.Fields(left), strings.Fields(right)
		if !ok || len(f) < 5 || len(g) < 2 {
			continue
		}
		dir := unescapeMount(f[4])
		if t := g[0]; t != "vfat" && t != "msdos" && t != "exfat" && t != "fuse.exfat" && t != "fuseblk" {
			continue
		}
		if dir == "/boot" || strings.HasPrefix(dir, "/boot/") || dir == "/efi" {
			continue
		}
		out = append(out, mount{dir, unescapeMount(g[1])})
	}
	return out
}

// unescapeMount 还原 mountinfo 里写成 \040 的空格等字符。
func unescapeMount(s string) string {
	var out bytes.Buffer
	for i := 0; i < len(s); i++ {
		if s[i] == '\\' && i+3 < len(s) && s[i+1] >= '0' && s[i+1] <= '3' {
			out.WriteByte((s[i+1]-'0')<<6 | (s[i+2]-'0')<<3 | (s[i+3] - '0'))
			i += 3
			continue
		}
		out.WriteByte(s[i])
	}
	return out.String()
}

// diskName 是 device 在 dir（/dev/disk/by-uuid、by-label）里的名字。
func diskName(dir, device string) string {
	entries, _ := os.ReadDir(dir)
	want, err := filepath.EvalSymlinks(device)
	for _, e := range entries {
		if got, e2 := filepath.EvalSymlinks(filepath.Join(dir, e.Name())); err == nil && e2 == nil && got == want {
			return strings.ReplaceAll(e.Name(), `\x20`, " ")
		}
	}
	return ""
}
