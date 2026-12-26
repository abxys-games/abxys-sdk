package main

import (
	"encoding/hex"
	"fmt"
	"slices"
	"strconv"
	"strings"
)

// 测试脚本（游戏项目的 tests/*.test），每行一条命令，# 之后是注释：
//
//	seed 42              随机数种子（默认 1），只能写在第一个按键或等待命令之前
//	platform rg34xx      在这个平台的设备描述下运行（默认 gnw-zelda），也可以是一个 profile.json；写在同样的位置。
//	                     snapshot 比较的是这个平台屏幕上的画面
//	screen hd            用这一层画面运行（pixel、hd、native，游戏要在 game.json 的 screens 里写了）；不写是能用的最高一层。
//	                     screen native 16:9 在正好是这一档画布的屏上用原生（4:3、3:2、16:9）。写在同样的位置
//	press a              按一下：按住 1 帧，再松开 1 帧（共 2 帧）
//	hold right 10        按住若干帧；同时按几个键用 +，例如 hold a+right 5
//	wait 30              不按键运行若干帧
//	expect score == 3    检查游戏用 gw_export_int 导出的整数，比较符 == != < <= > >=
//	expect sound jump    上一条 press、hold 或 wait 运行期间，游戏播放过名叫 jump 的声音（音效或音乐；名字是资源名）
//	expect nosound jump  上一条 press、hold 或 wait 运行期间没有播放过它
//	snapshot title       当前画面与 tests/golden/title.png 逐像素比较（gw test --update 生成或更新基准图）
//	restart              模拟断电后重新开机：游戏从 INIT 重新开始，存档保留
//	reopen               正常退出游戏再重新打开：先发 EXIT_REQUESTED 和 SHUTDOWN（游戏可以在这时存档），再从 INIT 开始
//	menu                 打开再关闭系统菜单（GAME 键）：游戏在下一帧之前收到 GW_EVENT_MENU_CLOSED
//	language zh-Hans     换系统的语言（en、zh-Hans，默认 en）：之后 gw_language() 返回它，重新开机后还在。给各语言截基准图；要是 game.json 的 languages 里有的。
//	                     游戏问过语言时，gw test 再在 languages 的各语言下运行一遍（这时 language 不起作用），导出的状态必须相同
//	powercut [50]        下一次存档写到这个百分比时断电，然后自动重新开机（检查存档的断电保护）
//	print [x y]          把这些导出值（不写就是全部）的当前值写进测试报告
//	watch [x y]          之后每运行一帧都把这些导出值写进测试报告；不带名字的 watch 关闭
//	sheet walk [4]       之后每运行 4 帧（不写是 1）截一张，拼成 build/test/<脚本名>-walk.png（每格标着帧号，最多 64 格），
//	                     给人和 AI 看动画；不带名字的 sheet 或脚本结束时写出。不与基准图比较
//	match duel 2 [cpu 1] [data@0 0a01]
//	                     游戏重新开始，按 game.json 的 netplay 里这个模式开一局对局：2 个席位，cpu 后面列出由 CPU 补的席位，
//	                     data@席位 是这个席位带进局的数据（十六进制，最多 16 字节）。队伍按席位顺序连着分
//	press@1 a、hold@1 right 10
//	                     给 1 号席位按键（对局里才有 1 号以上的席位）；不写 @ 的是 0 号席位
//	leave@1              1 号席位从下一帧起离开（断线或退出）：游戏收到 GW_EVENT_SEAT_LEFT，把它交给 CPU
//
// 对局的脚本按每个真人席位当本机（gw_match 的 me）各运行一遍，游戏用 gw_match_check 交出的状态哈希必须相同；
// 报告里写游戏用 gw_match_end 报的结果。
// expect 和 snapshot 失败后脚本继续运行，报告列出所有失败；游戏崩溃等错误才会停下。
// 按键名：up down left right a b start select。

// usesMatch 是脚本有 match 命令。
func (s *testScript) usesMatch() bool {
	return slices.ContainsFunc(s.cmds, func(c testCmd) bool { return c.op == "match" })
}

// humanSeats 是第一条 match 命令里真人的席位。
func (s *testScript) humanSeats() []int {
	for _, c := range s.cmds {
		if c.op == "match" {
			var out []int
			for seat := 0; seat < c.n; seat++ {
				if !slices.Contains(c.cpu, seat) {
					out = append(out, seat)
				}
			}
			return out
		}
	}
	return nil
}

// pressed 是脚本按过的全部按键（按位）。
func (s *testScript) pressed() uint32 {
	var mask uint32
	for _, c := range s.cmds {
		if c.op == "press" || c.op == "hold" {
			mask |= c.buttons
		}
	}
	return mask
}

// usesLanguage 是脚本有 language 命令。
func (s *testScript) usesLanguage() bool {
	return slices.ContainsFunc(s.cmds, func(c testCmd) bool { return c.op == "language" })
}

type testCmd struct {
	line    int
	text    string
	op      string
	buttons uint32
	n       int
	key     string
	cmp     string
	value   int64
	name    string
	keys    []string // print、watch
	seat    int      // press@、hold@、leave@ 的席位
	cpu     []int    // match：由 CPU 补的席位
	data    [][]byte // match：各席位带进局的数据
}

var buttonBits = map[string]uint32{"up": 1 << 0, "down": 1 << 1, "left": 1 << 2, "right": 1 << 3,
	"a": 1 << 4, "b": 1 << 5, "start": 1 << 6, "select": 1 << 7,
	"x": 1 << 8, "y": 1 << 9, "l1": 1 << 10, "r1": 1 << 11, "l2": 1 << 12, "r2": 1 << 13}

func parseButtons(s string) (uint32, error) {
	var b uint32
	for _, name := range strings.Split(s, "+") {
		bit, ok := buttonBits[name]
		if !ok {
			return 0, fmt.Errorf("unknown button %q (use up down left right a b start select x y l1 r1 l2 r2, joined with +)", name)
		}
		b |= bit
	}
	return b, nil
}

// testScript 是解析后的测试脚本。
type testScript struct {
	cmds     []testCmd
	seed     uint32
	platform string // 平台名或 profile.json 的路径
	screen   string // 画面模式（"pixel"、"hd"、"native"），空的是能用的最高一层
	ratio    string // screen native 后面写的原生档（"4:3"、"3:2"、"16:9"），空的是平台的屏选的那一档
}

func parseTestScript(file, src string) (script *testScript, err error) {
	var cmds []testCmd
	seed, plat, screen, ratio := uint32(1), "", "", "" // 平台没写时按档位挑（platformFor）
	acted := false
	for i, raw := range strings.Split(src, "\n") {
		text := raw
		if c := strings.IndexByte(text, '#'); c >= 0 {
			text = text[:c]
		}
		f := strings.Fields(text)
		if len(f) == 0 {
			continue
		}
		c := testCmd{line: i + 1, text: strings.Join(f, " "), op: f[0]}
		bad := func(format string, a ...any) error {
			return fmt.Errorf("%s:%d: %s", file, c.line, fmt.Sprintf(format, a...))
		}
		if op, seat, found := strings.Cut(c.op, "@"); found {
			v, err := strconv.Atoi(seat)
			if err != nil || v < 0 || v >= maxSeats || (op != "press" && op != "hold" && op != "leave") {
				return nil, bad("%q: only press, hold and leave take a seat, @0 to @%d", c.op, maxSeats-1)
			}
			c.op, c.seat = op, v
		} else if c.op == "leave" {
			return nil, bad("leave needs a seat, for example leave@1")
		}
		count := func(s string) (int, error) {
			n, err := strconv.Atoi(s)
			if err != nil || n < 1 || n > 1000000 {
				return 0, bad("%q is not a frame count", s)
			}
			return n, nil
		}
		switch {
		case c.op == "seed" && len(f) == 2:
			if acted {
				return nil, bad("seed must come before the first press, hold or wait")
			}
			v, err := strconv.ParseUint(f[1], 0, 32)
			if err != nil {
				return nil, bad("bad seed %q", f[1])
			}
			seed = uint32(v)
			continue
		case c.op == "platform" && len(f) == 2:
			if acted {
				return nil, bad("platform must come before the first press, hold or wait")
			}
			if strings.HasSuffix(f[1], ".json") { // 设备描述文件只能用 --platform 给：脚本可能是别人写的（改编来的项目），不替它读文件
				return nil, bad("platform %q must be the name of a platform", f[1])
			}
			plat = f[1]
			continue
		case c.op == "screen" && (len(f) == 2 || (len(f) == 3 && f[1] == "native")):
			if acted {
				return nil, bad("screen must come before the first press, hold or wait")
			}
			if !slices.Contains(screenModes, f[1]) {
				return nil, bad("screen must be pixel, hd or native, not %q", f[1])
			}
			screen = f[1]
			if len(f) == 3 {
				if ratioByName(f[2]) == nil {
					return nil, bad("screen native takes 4:3, 3:2 or 16:9, not %q", f[2])
				}
				ratio = f[2]
			}
			continue
		case c.op == "press" && len(f) == 2:
			if c.buttons, err = parseButtons(f[1]); err != nil {
				return nil, bad("%v", err)
			}
		case c.op == "hold" && len(f) == 3:
			if c.buttons, err = parseButtons(f[1]); err != nil {
				return nil, bad("%v", err)
			}
			if c.n, err = count(f[2]); err != nil {
				return nil, err
			}
		case c.op == "wait" && len(f) == 2:
			if c.n, err = count(f[1]); err != nil {
				return nil, err
			}
		case c.op == "expect" && len(f) == 3 && (f[1] == "sound" || f[1] == "nosound"):
			c.op, c.name = f[1], f[2]
		case c.op == "expect" && len(f) == 4:
			c.key, c.cmp = f[1], f[2]
			if !strings.Contains(" == != < <= > >= ", " "+c.cmp+" ") {
				return nil, bad("unknown comparison %q (use == != < <= > >=)", c.cmp)
			}
			if c.value, err = strconv.ParseInt(f[3], 0, 64); err != nil {
				return nil, bad("expect compares with an integer, got %q", f[3])
			}
		case c.op == "snapshot" && len(f) == 2:
			c.name = f[1]
			if strings.ContainsAny(c.name, "/\\.") {
				return nil, bad("snapshot names are plain words like 'title'")
			}
		case c.op == "print" || c.op == "watch":
			c.keys = f[1:]
		case c.op == "sheet" && len(f) <= 3:
			c.n = 1
			if len(f) >= 2 {
				c.name = f[1]
				if strings.ContainsAny(c.name, "/\\.") {
					return nil, bad("sheet names are plain words like 'walk'")
				}
			}
			if len(f) == 3 {
				v, err := strconv.Atoi(f[2])
				if err != nil || v < 1 || v > 1000 {
					return nil, bad("sheet takes a name and how many frames apart the pictures are, for example 'sheet walk 4'")
				}
				c.n = v
			}
		case c.op == "language" && len(f) == 2:
			if c.n = slices.Index(languageCodes, f[1]); c.n < 0 {
				return nil, bad("language must be %s, not %q", strings.Join(languageCodes, " or "), f[1])
			}
		case c.op == "leave" && len(f) == 1:
		case c.op == "match" && len(f) >= 3:
			c.name = f[1]
			if c.n, err = strconv.Atoi(f[2]); err != nil || c.n < 1 || c.n > maxSeats {
				return nil, bad("match takes a mode and 1 to %d seats, for example 'match duel 2'", maxSeats)
			}
			c.data = make([][]byte, maxSeats)
			for k := 3; k < len(f); k++ {
				if s, ok := strings.CutPrefix(f[k], "data@"); ok {
					v, err := strconv.Atoi(s)
					if err != nil || v < 0 || v >= c.n || k+1 >= len(f) {
						return nil, bad("data@SEAT HEX: seat 0 to %d, then the bytes in hex", c.n-1)
					}
					b, err := hex.DecodeString(f[k+1])
					if err != nil || len(b) > 16 {
						return nil, bad("data@%d: at most 16 bytes in hex, got %q", v, f[k+1])
					}
					c.data[v] = b
					f[k+1] = "data@" // 已经读过，下面找 cpu 席位的循环跳过它
					k++
				}
			}
			inCPU := false
			for _, w := range f[3:] {
				switch {
				case w == "cpu":
					inCPU = true
				case strings.HasPrefix(w, "data@"):
					inCPU = false
					continue
				case inCPU:
					v, err := strconv.Atoi(w)
					if err != nil || v < 0 || v >= c.n {
						return nil, bad("cpu lists seats 0 to %d, got %q", c.n-1, w)
					}
					c.cpu = append(c.cpu, v)
				default:
					return nil, bad("match: cannot parse %q (match MODE SEATS [cpu SEAT...] [data@SEAT HEX])", w)
				}
			}
			if len(c.cpu) == c.n {
				return nil, bad("match needs at least one human seat")
			}
		case (c.op == "restart" || c.op == "reopen" || c.op == "menu") && len(f) == 1:
		case c.op == "powercut" && len(f) <= 2:
			c.n = 50
			if len(f) == 2 {
				v, err := strconv.Atoi(strings.TrimSuffix(f[1], "%"))
				if err != nil || v < 0 || v > 99 {
					return nil, bad("powercut takes a percentage 0..99")
				}
				c.n = v
			}
		default:
			return nil, bad("cannot parse %q (commands: seed, platform, screen, press, hold, wait, expect, snapshot, restart, reopen, menu, powercut, print, watch, sheet, match, leave)", c.text)
		}
		acted = acted || c.op == "press" || c.op == "hold" || c.op == "wait" || c.op == "match"
		cmds = append(cmds, c)
	}
	return &testScript{cmds: cmds, seed: seed, platform: plat, screen: screen, ratio: ratio}, nil
}

func compareInt(got int64, cmp string, want int64) bool {
	switch cmp {
	case "==":
		return got == want
	case "!=":
		return got != want
	case "<":
		return got < want
	case "<=":
		return got <= want
	case ">":
		return got > want
	default:
		return got >= want
	}
}
