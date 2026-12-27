package main

import (
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
)

// isPlaceholder reports whether a text is one that still has to be written: only dots ("..."), or something in
// angle brackets such as "<Simplified Chinese>". The examples in the project guides use such texts, and without
// this check a copied one would end up on the game's page. A text that merely contains "<" or ends in "..." is fine.
func isPlaceholder(s string) bool {
	s = strings.TrimSpace(s)
	return s != "" && strings.Trim(s, ".…") == "" || len(s) > 2 && s[0] == '<' && s[len(s)-1] == '>'
}

// placeholders lists the fields of a JSON file of the project (game.json or store.json) that still hold a
// placeholder, one problem for each. It looks at every text in the file, so new fields need nothing here.
func placeholders(dir, file, code string) []problem {
	raw, err := os.ReadFile(filepath.Join(dir, file))
	if err != nil {
		return nil // the caller reports a file that is missing or malformed
	}
	var doc any
	if json.Unmarshal(raw, &doc) != nil {
		return nil
	}
	var out []problem
	var walk func(at string, v any)
	walk = func(at string, v any) {
		switch v := v.(type) {
		case string:
			if isPlaceholder(v) {
				out = append(out, problem{Code: code, Message: fmt.Sprintf("%s: %s is still the placeholder %q", file, at, v),
					Fix: "write the real text; fields named zh or ending in _zh are in Simplified Chinese, those named en or ending in _en in English"})
			}
		case []any:
			for i, e := range v {
				walk(fmt.Sprintf("%s[%d]", at, i), e)
			}
		case map[string]any:
			keys := make([]string, 0, len(v))
			for k := range v {
				keys = append(keys, k)
			}
			sort.Strings(keys)
			for _, k := range keys {
				if at == "" {
					walk(k, v[k])
				} else {
					walk(at+"."+k, v[k])
				}
			}
		}
	}
	walk("", doc)
	return out
}
