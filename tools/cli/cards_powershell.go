package main

// Cards on Windows. The player runs gw in WSL2, which does not mount cards plugged in later, and mounting them
// there needs administrator rights. So the PowerShell that comes with Windows is asked to list and copy
// (docs/creators.md).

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

// powershell is the PowerShell of Windows. Tests replace it. If it is not in PATH (WSL2 can leave out the PATH
// of Windows), a fixed location is used.
var powershell = func() string {
	if p, err := exec.LookPath("powershell.exe"); err == nil {
		return p
	}
	return "/mnt/c/Windows/System32/WindowsPowerShell/v1.0/powershell.exe"
}

// runQuiet runs a command and returns its standard output. An error includes its standard error. It waits at
// most 2 minutes.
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

// runPowerShell runs a script. The whole script is passed encoded, so the quoting rules of the command lines on
// both sides do not apply.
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

// psQuote writes s as a PowerShell string.
func psQuote(s string) string { return "'" + strings.ReplaceAll(s, "'", "''") + "'" }

// windowsFiles is a card on Windows with the drive letter drive (for example "E:"). found holds the cardProbes
// queried in one go when listing cards: the key is the path and the value is the content of the file, or nil
// for directories and large files.
type windowsFiles struct {
	drive string
	found map[string][]byte
	// toWindows converts a path on the side of gw to one that Windows understands.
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

// withTemp gives fn a temporary file as two paths: the one for gw and the one for Windows.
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

// eject uses "Eject" of Windows Explorer. It works in the background, so the card counts as ejected only when
// the drive is gone; it waits at most 10 seconds.
func (f *windowsFiles) eject() bool {
	out, err := runPowerShell(fmt.Sprintf(`$d=%s
$i=(New-Object -ComObject Shell.Application).Namespace(17).ParseName($d)
if ($i) { $i.InvokeVerb('Eject') }
for ($n=0; $n -lt 20 -and (Test-Path -LiteralPath "$d\"); $n++) { Start-Sleep -Milliseconds 500 }
if (Test-Path -LiteralPath "$d\") { 'busy' } else { 'ejected' }`, psQuote(f.drive)))
	return err == nil && strings.TrimSpace(string(out)) == "ejected"
}

// windowsVolumes lists the FAT and exFAT drives on Windows and reads the files needed to recognize cards at the
// same time.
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
