package main

// Windows 上的卡。玩家在 WSL2 里运行 gw：WSL2 不会自动挂载后插的卡，自己挂载又要管理员权限，所以请 Windows 自带的
// PowerShell 列出和拷贝（docs/creators.md 的“拷进卡”）。

import (
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/binary"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
	"unicode/utf16"
)

// powershell 是 Windows 的 PowerShell，测试时换掉。不在 PATH 里时（WSL2 可以关掉 Windows 的 PATH）用固定的位置。
var powershell = func() string {
	if p, err := exec.LookPath("powershell.exe"); err == nil {
		return p
	}
	return "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe"
}

// runQuiet 运行一条命令，返回标准输出；出错时错误里带着它的标准错误。最多等 2 分钟。
func runQuiet(args ...string) ([]byte, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Minute)
	defer cancel()
	out, err := exec.CommandContext(ctx, args[0], args[1:]...).Output()
	var ee *exec.ExitError
	if errors.As(err, &ee) && len(ee.Stderr) > 0 {
		return out, fmt.Errorf("%s: %s", filepath.Base(args[0]), strings.TrimSpace(string(ee.Stderr)))
	}
	return out, err
}

// runPowerShell 运行一段脚本。脚本整段编码后传过去，不经过两边命令行的引号规则。
func runPowerShell(script string) ([]byte, error) {
	script = "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'\n" +
		"try {\n[Console]::OutputEncoding=[Text.Encoding]::UTF8\n" + script +
		"\n} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }"
	var raw []byte
	for _, u := range utf16.Encode([]rune(script)) {
		raw = binary.LittleEndian.AppendUint16(raw, u)
	}
	out, err := runQuiet(powershell(), "-NoProfile", "-NonInteractive", "-EncodedCommand", base64.StdEncoding.EncodeToString(raw))
	return []byte(strings.TrimPrefix(string(out), "\ufeff")), err
}

// psQuote 把 s 写成 PowerShell 的字符串。
func psQuote(s string) string { return "'" + strings.ReplaceAll(s, "'", "''") + "'" }

// windowsFiles 是 Windows 上盘符为 drive（例如 "E:"）的卡。found 是列卡时一次问回来的 cardProbes：
// 键是路径，值是文件的内容，目录和大文件是 nil。
type windowsFiles struct {
	drive string
	found map[string][]byte
	// toWindows 把 gw 这边的路径换成 Windows 认得的。
	toWindows func(string) (string, error)
}

func (f *windowsFiles) full(path string) string {
	return psQuote(f.drive + `\` + strings.ReplaceAll(path, "/", `\`))
}

func (f *windowsFiles) has(path string) bool { _, ok := f.found[path]; return ok }

func (f *windowsFiles) read(path string) []byte {
	if data, ok := f.found[path]; ok {
		return data
	}
	var got []byte
	err := f.withTemp(func(tmp, win string) error {
		_, err := runPowerShell(fmt.Sprintf("Copy-Item -LiteralPath %s -Destination %s", f.full(path), psQuote(win)))
		if err == nil {
			got, err = os.ReadFile(tmp)
		}
		return err
	})
	if err != nil {
		return nil
	}
	return got
}

// withTemp 给 fn 一个临时文件的两种路径：gw 用的和 Windows 用的。
func (f *windowsFiles) withTemp(fn func(tmp, win string) error) error {
	dir, err := os.MkdirTemp("", "gw-card-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	win, err := f.toWindows(dir)
	if err != nil {
		return err
	}
	sep := `\`
	if !strings.Contains(win, `\`) {
		sep = "/"
	}
	return fn(filepath.Join(dir, "game.gwp"), win+sep+"game.gwp")
}

func (f *windowsFiles) put(path string, data []byte) error {
	sum := sha256.Sum256(data)
	return f.withTemp(func(tmp, win string) error {
		if err := os.WriteFile(tmp, data, 0o644); err != nil {
			return err
		}
		_, err := runPowerShell(fmt.Sprintf(`$dst=%s; $new="$dst.new"
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
try {
  Copy-Item -LiteralPath %s -Destination $new -Force
  if ((Get-FileHash -LiteralPath $new -Algorithm SHA256).Hash -ne %s) { throw 'the card did not keep what was written to it' }
  Move-Item -LiteralPath $new -Destination $dst -Force
} finally { if (Test-Path -LiteralPath $new) { Remove-Item -LiteralPath $new -Force } }`,
			f.full(path), psQuote(win), psQuote(hex.EncodeToString(sum[:]))))
		return err
	})
}

// eject 用资源管理器的“弹出”。它在后台做，等到盘不见了才算弹出，最多等 10 秒。
func (f *windowsFiles) eject() bool {
	out, err := runPowerShell(fmt.Sprintf(`$d=%s
$i=(New-Object -ComObject Shell.Application).Namespace(17).ParseName($d)
if ($i) { $i.InvokeVerb('Eject') }
for ($n=0; $n -lt 20 -and (Test-Path -LiteralPath "$d\"); $n++) { Start-Sleep -Milliseconds 500 }
if (Test-Path -LiteralPath "$d\") { 'busy' } else { 'ejected' }`, psQuote(f.drive)))
	return err == nil && strings.TrimSpace(string(out)) == "ejected"
}

// windowsVolumes 列出 Windows 上的 FAT、exFAT 盘，顺便把认卡要看的文件一次读回来。
func windowsVolumes(toWindows func(string) (string, error)) ([]volume, error) {
	var probes []string
	for _, p := range cardProbes() {
		probes = append(probes, psQuote(p))
	}
	out, err := runPowerShell(`$probes=@(` + strings.Join(probes, ",") + `)
$out=@(Get-CimInstance Win32_LogicalDisk | Where-Object { @('FAT','FAT32','exFAT') -contains $_.FileSystem } | ForEach-Object {
  $found=@{}
  foreach ($p in $probes) {
    $f=$_.DeviceID + '\' + $p.Replace('/','\')
    if (Test-Path -LiteralPath $f -PathType Container) { $found[$p]='' }
    elseif (Test-Path -LiteralPath $f) {
      $found[$p]=''
      if ((Get-Item -LiteralPath $f -Force).Length -le 4096) { $found[$p]=[Convert]::ToBase64String([IO.File]::ReadAllBytes($f)) }
    }
  }
  [pscustomobject]@{drive=$_.DeviceID; label=[string]$_.VolumeName; serial=[string]$_.VolumeSerialNumber; size=[uint64]$_.Size; free=[uint64]$_.FreeSpace; found=$found}
})
ConvertTo-Json -Compress -Depth 4 -InputObject $out`)
	if err != nil {
		return nil, fmt.Errorf("Windows did not list the cards: %w", err)
	}
	var disks []struct {
		Drive, Label, Serial string
		Size, Free           uint64
		Found                map[string][]byte
	}
	if err := json.Unmarshal(out, &disks); err != nil {
		return nil, fmt.Errorf("Windows did not list the cards: %w", err)
	}
	var vols []volume
	for _, d := range disks {
		vols = append(vols, volume{Path: d.Drive + `\`, Label: d.Label, Serial: d.Serial, Size: d.Size, Free: d.Free,
			files: &windowsFiles{drive: d.Drive, found: d.Found, toWindows: toWindows}})
	}
	return vols, nil
}
