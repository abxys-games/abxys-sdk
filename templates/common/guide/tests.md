# 测试

## 单元测试（tests/*_test.c）

单元测试直接调用游戏里的函数，不用靠按键把局面摆出来。要测的函数不能是 `static`，在 `src/` 下的头文件（模板里是 `src/game.h`）声明。

```c
#include <gw/gw_test.h>
#include "game.h"

GW_TEST(cannot_reverse)            // 报告里叫 turn/cannot_reverse（文件名去掉 _test.c / 测试名）
{
    GW_EXPECT_EQ(turn(DIR_RIGHT, GW_BUTTON_LEFT), -1);
}
```

| 检查 | 含义 |
|---|---|
| `GW_EXPECT(cond)` | 条件为真 |
| `GW_EXPECT_EQ(a, b)`，`_NE` `_LT` `_LE` `_GT` `_GE` | 整数比较，a 是实际值，b 是期望值 |
| `GW_EXPECT_STR_EQ(a, b)` | 字符串相等 |
| `GW_EXPECT_MEM_EQ(a, b, n)` | 前 n 个字节相等 |
| `GW_FAIL("why")` | 无条件失败 |

- 检查失败后测试继续运行；想在失败时停下就写 `if (!GW_EXPECT(...)) return;`。
- 每个测试单独起一个进程：全局变量从初始值开始，存档目录是空的，随机数种子是 1，`gw` 函数表可以用（资源、存档、`gw_random` 都行；`assets.h` 也可以包含）。`game_init` 不会被调用，需要时测试自己调。
- 打开了 AddressSanitizer：一个测试越界或崩溃只算它自己失败，报告的 `log` 里有原因。
- 规则代码不调用绘制和声音，就能在单元测试里随意组合局面。

## 测试脚本（tests/*.test）

每行一条命令，`#` 之后是注释。每个脚本从开机（INIT 之后、第 0 帧之前）开始。

```
seed 42              # 随机数种子（默认 1），写在最前面
platform rg34xx      # 在这台设备上运行（默认按档位：经典档 gnw-zelda，现代档 rg34xx；rg34xx 的效果等级是 2，屏幕 720×480，画面放大 2 倍居中），写在最前面
screen hd            # 用这一层画面运行（pixel、hd、native，游戏要在 screens 里写了；默认是能用的最高一层），写在最前面；
                     # screen native 16:9 在正好是这一档画布的屏上用原生（4:3、3:2、16:9）
press start          # 按一下：按住 1 帧再松开 1 帧
hold right 10        # 按住 10 帧；同时按多个键：hold a+right 5
wait 30              # 不按键运行 30 帧
expect score == 3    # 检查 gw_export_int 导出的值：== != < <= > >=
expect sound jump    # 上一条 press / hold / wait 运行期间播过名叫 jump 的声音（音效或音乐，名字是素材名）
expect nosound jump  # 这期间没有播过它
snapshot title       # 与 tests/golden/title.png 逐像素比较（至少运行过 1 帧）
restart              # 模拟断电重开：游戏从 game_init 重新开始，存档保留
reopen               # 正常退出再重新进入：先收到 GW_EVENT_EXIT_REQUESTED（可以存档），再从 game_init 开始
language zh-Hans     # 换系统语言（game.json 的 languages 里要有），之后 gw_language() 返回它，重新开机后还在；给各语言截基准图用
menu                 # 打开再关闭系统菜单：下一帧之前收到 GW_EVENT_MENU_CLOSED
powercut             # 下一次存档写到一半时断电，然后自动重开（检查存档的断电保护）。写在触发存档的那一步前面；游戏在退出时存档的，后面写 reopen
print x y            # 把导出值的当前值写进报告（不写名字就是全部）
watch x y            # 之后每一帧都把这些值写进报告，单独一个 watch 关闭
sheet walk 4         # 之后每 4 帧截一张，到单独一个 sheet 或脚本结束时拼成 build/test/<脚本>-walk.png（看动画用，不比较）
match duel 2 cpu 1   # 游戏重新开始，按 netplay 的 duel 模式开一局：2 个席位，1 号由 CPU 补；data@0 0a01 给 0 号席位带进局的数据
press@1 a            # 给 1 号席位按键（hold@1 right 10 也一样）；不写 @ 的是 0 号席位
leave@1              # 1 号席位从下一帧起离开：游戏收到 GW_EVENT_SEAT_LEFT
```

对局的脚本还会按每个真人席位当本机各运行一遍，`gw_match_check` 交出的状态必须相同；报告里写着 `gw_match_end` 报的结果。

`expect` 和 `snapshot` 失败后脚本照常往下跑，报告列出所有失败和 `print` / `watch` 的输出（`gw test --json` 里是每个测试的 `values`）。

写测试的建议：每个会出声的事件（跳、得分、失败）用 `expect sound` 检查一次，声音听不到，只能靠它确认接上了。按效果等级画得不一样时，另写一个带 `platform rg34xx` 的脚本给增强的画面做 `snapshot`。规则用单元测试覆盖，脚本测按键流程，每个流程至少一个 `expect`；关键画面（标题、游戏中、结束）各一个 `snapshot`；用固定种子让随机结果可复现。想知道某个值在哪一帧变成多少，用 `watch` 看逐帧的变化，再按看到的帧号写 `expect`。
