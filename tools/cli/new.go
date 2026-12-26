package main

import (
	"fmt"
	"io"
	"io/fs"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"sort"
	"strings"

	"github.com/abxys-games/abxys-sdk"
)

type newResult struct {
	Path     string   `json:"path"`
	Template string   `json:"template"`
	ID       string   `json:"id"`
	Name     string   `json:"name"`
	Files    []string `json:"files"`
	Next     []string `json:"next"`
}

var projectName = regexp.MustCompile(`^[a-z][a-z0-9-]{0,39}$`)
var gameID = regexp.MustCompile(`^[a-z][a-z0-9-]*(\.[a-z][a-z0-9-]*)+$`)

func templateNames() []string {
	entries, _ := gwgo.Templates.ReadDir("templates")
	var names []string
	for _, e := range entries {
		if e.IsDir() && e.Name() != "common" {
			names = append(names, e.Name())
		}
	}
	sort.Strings(names)
	return names
}

func cmdNew(args []string, stdout, stderr io.Writer) int {
	flags, jsonOut := newFlagSet("new")
	tmpl := flags.String("template", "blank", "template: "+strings.Join(templateNames(), " or "))
	id := flags.String("id", "", "game id in reverse-domain form (default com.example.<name>)")
	tier := flags.String("tier", "modern", "modern (the default: modern handhelds, the width follows the screen) or classic "+
		"(320×240, also runs on the G&W; the template's golden images are for the modern tier, so the first 'gw test --update' writes new ones)")
	pos, code, done := parseArgs(flags, "new", args, 1, stdout, stderr)
	if done {
		return code
	}
	out := newOutput("new")
	res := &newResult{Template: *tmpl, Files: []string{}, Next: []string{}}
	out.Result = res
	finish := func() int {
		return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
			fmt.Fprintf(w, "created %s from the %s template (%d files)\n", res.Path, res.Template, len(res.Files))
			for _, n := range res.Next {
				fmt.Fprintf(w, "  %s\n", n)
			}
		})
	}
	if len(pos) != 1 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: "gw new needs the project directory name",
			Fix: "gw new my-game [--template snake]"})
		return finish()
	}
	dir := pos[0]
	base := filepath.Base(dir)
	if !projectName.MatchString(base) {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments",
			Message: fmt.Sprintf("project name %q must start with a lowercase letter and use only a-z, 0-9 and -", base),
			Fix:     "gw new my-game"})
		return finish()
	}
	if _, err := gwgo.Templates.ReadDir("templates/" + *tmpl); err != nil || *tmpl == "common" {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown template %q", *tmpl),
			Fix: "use --template " + strings.Join(templateNames(), " or --template ")})
		return finish()
	}
	if *tier != "modern" && *tier != "classic" {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("unknown tier %q", *tier), Fix: "use --tier modern or --tier classic"})
		return finish()
	}
	if *id == "" {
		*id = "com.example." + base
	}
	if !gameID.MatchString(*id) || len(*id) >= 64 {
		out.fail(exitUsage, problem{Code: "usage.bad_arguments", Message: fmt.Sprintf("game id %q is not reverse-domain like org.example.snake", *id),
			Fix: "pass --id org.yourname." + base})
		return finish()
	}
	if entries, err := os.ReadDir(dir); err == nil && len(entries) > 0 {
		out.fail(exitFailed, problem{Code: "new.exists", Message: dir + " already exists and is not empty",
			Fix: "choose another name or remove the directory"})
		return finish()
	}
	res.Path, res.ID = dir, *id
	res.Name = strings.ToUpper(base[:1]) + strings.ReplaceAll(base[1:], "-", " ")
	for _, src := range []string{"templates/common", "templates/" + *tmpl} {
		err := fs.WalkDir(gwgo.Templates, src, func(p string, d fs.DirEntry, err error) error {
			if err != nil || d.IsDir() {
				return err
			}
			rel := strings.TrimPrefix(p, src+"/")
			// 基准图按档位各有一套：tests/golden/ 是现代档的，tests/golden-classic/ 是经典档的，项目里只放本档位的那套。
			if classic, ok := strings.CutPrefix(rel, "tests/golden-classic/"); ok {
				if *tier != "classic" {
					return nil
				}
				rel = "tests/golden/" + classic
			} else if *tier == "classic" && (strings.HasPrefix(rel, "tests/golden/") || strings.HasPrefix(rel, "tests/native-")) {
				return nil // 经典档没有原生，也不放原生的测试脚本
			}
			data, err := gwgo.Templates.ReadFile(p)
			if err != nil {
				return err
			}
			if ext := path.Ext(rel); ext != ".png" && ext != ".wav" {
				if data, err = renderTemplate(data, res.Name, res.ID, *tier); err != nil {
					return err
				}
			}
			if rel == "game.json" && *tier == "classic" {
				// 经典档只有像素一层，去掉模板默认的高清和原生（screens 只有现代档能写）。
				data = []byte(strings.NewReplacer(`"tier": "modern"`, `"tier": "classic"`,
					`"targets": ["aarch64"]`, `"targets": ["armv7em-dp"]`, "  \"screens\": [\"hd\", \"4:3\", \"3:2\", \"16:9\"],\n", "").Replace(string(data)))
			}
			dst := filepath.Join(dir, filepath.FromSlash(rel))
			if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
				return err
			}
			res.Files = append(res.Files, rel)
			return os.WriteFile(dst, data, 0o644)
		})
		if err != nil {
			out.fail(exitInternal, problem{Code: "internal.io", Message: err.Error()})
			return finish()
		}
	}
	sort.Strings(res.Files)
	res.Next = []string{"cd " + dir, "gw test", "gw run", "read AGENTS.md before changing the game"}
	return finish()
}
