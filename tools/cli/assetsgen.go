package main

import (
	"bytes"
	"fmt"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"

	"github.com/abxys-games/abxys-sdk/tools/assets"
)

// assetCall matches gw_asset("name") in source code. Direct calls to gw->assets->open are not checked: they try
// a name on purpose.
var assetCall = regexp.MustCompile(`\bgw_asset\(\s*"((?:[^"\\]|\\.)*)"\s*\)`)

// prepareAssets compiles assets/ and generates the asset header build/gen/assets.h (it is not rewritten if its
// content is unchanged, to avoid a recompilation). It also checks that every name in gw_asset("name") in srcs
// exists. It returns the directory of the header, to be added to -I when compiling the game.
func prepareAssets(dir string, srcs []string) (string, *problem) {
	m, p := loadManifest(dir) // the profile determines how image colors are stored
	if p != nil {
		return "", p
	}
	list, err := assets.CompileDir(filepath.Join(dir, "assets"), m.tier())
	if err != nil {
		return "", &problem{Code: "assets.failed", Message: err.Error(), Fix: "fix the asset files under assets/"}
	}
	header, err := assets.Header(list)
	if err != nil {
		return "", &problem{Code: "assets.failed", Message: err.Error(), Fix: "rename one of the files under assets/"}
	}
	gen := filepath.Join(dir, "build", "gen")
	path := filepath.Join(gen, "assets.h")
	if old, err := os.ReadFile(path); err != nil || !bytes.Equal(old, []byte(header)) {
		if err := os.MkdirAll(gen, 0o755); err != nil {
			return "", &problem{Code: "internal.io", Message: err.Error()}
		}
		if err := os.WriteFile(path, []byte(header), 0o644); err != nil {
			return "", &problem{Code: "internal.io", Message: err.Error()}
		}
	}
	if m.Effects != nil {
		path, text := filepath.Join(gen, "effects.h"), []byte(m.Effects.header())
		if old, err := os.ReadFile(path); err != nil || !bytes.Equal(old, text) {
			if err := os.WriteFile(path, text, 0o644); err != nil {
				return "", &problem{Code: "internal.io", Message: err.Error()}
			}
		}
	}
	linkSDKHeaders(dir)
	names := map[string]bool{}
	for _, a := range list {
		names[a.Name] = true
	}
	var bad []string
	for _, src := range srcs {
		data, err := os.ReadFile(src)
		if err != nil {
			continue
		}
		rel, _ := filepath.Rel(dir, src)
		for i, line := range strings.Split(string(data), "\n") {
			for _, m := range assetCall.FindAllStringSubmatch(line, -1) {
				if !names[m[1]] {
					bad = append(bad, fmt.Sprintf("%s:%d: gw_asset(\"%s\"): no asset is named %q", filepath.ToSlash(rel), i+1, m[1], m[1]))
				}
			}
		}
	}
	if len(bad) > 0 {
		var known []string
		for n := range names {
			known = append(known, n)
		}
		sort.Strings(known)
		if len(known) > 20 {
			known = append(known[:20], "...")
		}
		return "", &problem{Code: "build.unknown_asset", Message: strings.Join(bad, "\n"),
			Fix: "use one of the assets (" + strings.Join(known, " ") + "); #include \"assets.h\" and write ASSET_NAME instead of " +
				"gw_asset(\"name\") so the compiler catches misspelled names"}
	}
	return gen, nil
}

// assetScanSources returns the source files in which to check gw_asset names: the .c and .h files under src/,
// plus extra (unit tests).
func assetScanSources(dir string, extra []string) []string {
	var out []string
	_ = filepath.WalkDir(filepath.Join(dir, "src"), func(p string, d os.DirEntry, err error) error {
		if err == nil && !d.IsDir() && (strings.HasSuffix(p, ".c") || strings.HasSuffix(p, ".h")) {
			out = append(out, p)
		}
		return nil
	})
	return append(out, extra...)
}

var cComment = regexp.MustCompile(`(?s)/\*.*?\*/|//[^\n]*`)

// pausesOnWake tells whether the game handles GW_EVENT_RESUME: every game must show its own pause after waking from
// sleep. gw pack notes it in the package (packager.CodePausesOnWake), and gw test reminds of it when it is missing.
func pausesOnWake(dir string) bool {
	for _, f := range assetScanSources(dir, nil) {
		if src, err := os.ReadFile(f); err == nil && bytes.Contains(cComment.ReplaceAll(src, nil), []byte("GW_EVENT_RESUME")) {
			return true
		}
	}
	return false
}

// linkSDKHeaders makes build/sdk-include a symbolic link to the SDK headers that come with this gw, so that
// developers and AI can read the documentation in gw/gw.h, gw/gw_api.h and gw/kit/*.h. Failing to create the
// link is not an error: it is only for reading.
func linkSDKHeaders(dir string) {
	sdk, err := sdkRoot()
	if err != nil {
		return
	}
	target := filepath.Join(sdk, "sdk", "include")
	link := filepath.Join(dir, "build", "sdk-include")
	if cur, err := os.Readlink(link); err == nil && cur == target {
		return
	}
	_ = os.Remove(link)
	_ = os.MkdirAll(filepath.Dir(link), 0o755)
	_ = os.Symlink(target, link)
}
