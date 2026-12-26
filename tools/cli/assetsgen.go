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

// assetCall 匹配源码里的 gw_asset("名字")。直接调 gw->assets->open 的不检查：那是有意按名字试探。
var assetCall = regexp.MustCompile(`\bgw_asset\(\s*"((?:[^"\\]|\\.)*)"\s*\)`)

// prepareAssets 编译 assets/，生成资源头文件 build/gen/assets.h（内容不变时不重写，免得触发重新编译），
// 并检查 srcs 里 gw_asset("名字") 写的名字都存在。返回头文件所在的目录，编译游戏时加进 -I。
func prepareAssets(dir string, srcs []string) (string, *problem) {
	m, p := loadManifest(dir) // 档位决定图像的颜色怎么存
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

// assetScanSources 是要检查 gw_asset 名字的源文件：src/ 下的 .c 和 .h，加上 extra（单元测试）。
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

// linkSDKHeaders 让 build/sdk-include 指向这个 gw 自带的 SDK 头文件（符号链接），开发者和 AI 可以直接读
// gw/gw.h、gw/gw_api.h 和 gw/kit/*.h 里的说明。建不了链接时不算错：它只是给人看的。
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
