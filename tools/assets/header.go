package assets

import (
	"fmt"
	"sort"
	"strings"
)

// 资源头文件：gw 每次编译游戏前按 assets/ 生成 build/gen/assets.h，游戏 #include "assets.h" 后
// 用 ASSET_名字 代替 gw_asset("名字")。名字写错在编译期报错；图像另有大小、帧数和素材里写的元数据：
//
//	#define ASSET_COUNT 12                 资源总数
//	enum { ASSET_HERO = 3, ... };          句柄（资源按名字排序后的序号加 1，与 gw_asset 返回的相同）
//	#define ASSET_HERO_W 16                一帧的宽、高和帧数
//	#define ASSET_HERO_H 16
//	#define ASSET_HERO_FRAMES 4
//	#define ASSET_HERO_ORIGIN_X 8          origin=8,15
//	#define ASSET_HERO_ORIGIN_Y 15
//	#define ASSET_HERO_BOX_X 3             box=3,2,10,14（另有 _BOX_Y、_BOX_W、_BOX_H）
//	#define ASSET_HERO_WALK_FIRST 1        anim=walk:1-3@8（另有 _WALK_COUNT 3、_WALK_TICKS 8）
//	#define ASSET_LEVEL_W 20               地图的列数、行数和物体数（_H、_OBJECTS）
//	#define ASSET_CJK_H 12                 点阵字体的行高和字形数（_GLYPHS）
//
// 名字里字母数字以外的字符（/ . - 等）换成 _，字母大写。

// Ident 返回资源名对应的 C 标识符（不带 ASSET_ 前缀）。
func Ident(name string) string {
	var b strings.Builder
	for _, r := range strings.ToUpper(name) {
		if (r >= 'A' && r <= 'Z') || (r >= '0' && r <= '9') {
			b.WriteRune(r)
		} else {
			b.WriteByte('_')
		}
	}
	return b.String()
}

// Header 生成资源头文件的内容。list 是 CompileDir 的结果。
func Header(list []Asset) (string, error) {
	sorted := append([]Asset(nil), list...)
	sort.Slice(sorted, func(i, j int) bool { return sorted[i].Name < sorted[j].Name })
	var b strings.Builder
	b.WriteString("/* 由 gw 根据 assets/ 生成，每次编译前重写，不要手改。用 ASSET_名字 代替 gw_asset(\"名字\")。 */\n")
	b.WriteString("#ifndef GW_GENERATED_ASSETS_H\n#define GW_GENERATED_ASSETS_H\n\n")
	fmt.Fprintf(&b, "#define ASSET_COUNT %d /* 资源总数，句柄是 1..ASSET_COUNT；gw_preload_all(ASSET_COUNT) 预加载全部 */\n\n", len(sorted))
	kinds := map[uint32]string{TypeImage: "image", TypePalette: "palette", TypeSound: "sound", TypeData: "data", TypeMap: "map", TypeFont: "font", TypeTFont: "smooth font"}
	defined := map[string]string{"ASSET_COUNT": ""} // 宏名 -> 来自哪个资源；资源总数占着 ASSET_COUNT
	define := func(macro, from string) error {
		if other, ok := defined[macro]; ok && other == "" {
			return fmt.Errorf("asset %q becomes %s, which is the number of assets in assets.h; rename the asset", from, macro)
		} else if ok {
			return fmt.Errorf("assets %q and %q both become %s in assets.h; rename one of them", other, from, macro)
		}
		defined[macro] = from
		return nil
	}
	if len(sorted) > 0 {
		b.WriteString("enum {\n")
		for i, a := range sorted {
			id := "ASSET_" + Ident(a.Name)
			if err := define(id, a.Name); err != nil {
				return "", err
			}
			note := kinds[a.Type]
			if a.Image != nil {
				note = fmt.Sprintf("image %dx%d, %d frame(s)", a.Image.W, a.Image.H, a.Image.Frames)
			}
			if a.Map != nil {
				note = fmt.Sprintf("map %dx%d, %d object(s)", a.Map.W, a.Map.H, a.Map.Objects)
			}
			if a.Font != nil {
				note = fmt.Sprintf("%s, %d px lines, %d glyph(s)", kinds[a.Type], a.Font.Height, a.Font.Glyphs)
			}
			fmt.Fprintf(&b, "    %s = %d, /* %s: %s */\n", id, i+1, a.Name, note)
		}
		b.WriteString("};\n")
	}
	for _, a := range sorted {
		if ft := a.Font; ft != nil {
			id := "ASSET_" + Ident(a.Name)
			b.WriteByte('\n')
			for _, v := range []struct {
				suffix string
				v      int
			}{{"_H", ft.Height}, {"_GLYPHS", ft.Glyphs}, {"_BASELINE", ft.Baseline}} {
				if v.suffix == "_BASELINE" && v.v == 0 {
					continue // 点阵字没有基线
				}
				if err := define(id+v.suffix, a.Name); err != nil {
					return "", err
				}
				fmt.Fprintf(&b, "#define %s%s %d\n", id, v.suffix, v.v)
			}
		}
		if mp := a.Map; mp != nil {
			id := "ASSET_" + Ident(a.Name)
			b.WriteByte('\n')
			for _, v := range []struct {
				suffix string
				v      int
			}{{"_W", mp.W}, {"_H", mp.H}, {"_OBJECTS", mp.Objects}} {
				if err := define(id+v.suffix, a.Name); err != nil {
					return "", err
				}
				fmt.Fprintf(&b, "#define %s%s %d\n", id, v.suffix, v.v)
			}
		}
		m := a.Image
		if m == nil {
			continue
		}
		id := "ASSET_" + Ident(a.Name)
		b.WriteByte('\n')
		put := func(suffix string, v int) error {
			if err := define(id+suffix, a.Name); err != nil {
				return err
			}
			fmt.Fprintf(&b, "#define %s%s %d\n", id, suffix, v)
			return nil
		}
		type value struct {
			suffix string
			v      int
		}
		vals := []value{{"_W", m.W}, {"_H", m.H}, {"_FRAMES", m.Frames}}
		if m.Origin != nil {
			vals = append(vals, value{"_ORIGIN_X", m.Origin[0]}, value{"_ORIGIN_Y", m.Origin[1]})
		}
		if m.Box != nil {
			for i, s := range []string{"_BOX_X", "_BOX_Y", "_BOX_W", "_BOX_H"} {
				vals = append(vals, value{s, m.Box[i]})
			}
		}
		for _, x := range m.Anims {
			n := "_" + Ident(x.Name)
			vals = append(vals, value{n + "_FIRST", x.First}, value{n + "_COUNT", x.Count}, value{n + "_TICKS", x.Ticks})
		}
		for _, v := range vals {
			if err := put(v.suffix, v.v); err != nil {
				return "", err
			}
		}
	}
	b.WriteString("\n#endif\n")
	return b.String(), nil
}
