# ABXYS SDK

[English](README.md)

给开源掌机做游戏、发布到 [ABXYS](https://abxys.com) 要用的东西都在这里：C 语言的 SDK，`gw` 命令，不用掌机就能运行和测试游戏的桌面运行环境，以及项目模板。

通常让能在你电脑上执行命令的 AI 编程工具来用它。`gw new` 新建的项目里有 `AGENTS.md` 和 `guide/`，把全部接口、素材格式、测试脚本和设备限制都告诉 AI；你说想要什么游戏，做出来自己玩。

## 装环境

macOS（Apple 芯片）或 Linux，Windows 在 WSL2 里：

```sh
curl -fsSL https://abxys.com/download/gw.sh | sh
```

它把 `gw` 装到 `~/.local/bin`，再用 `gw setup` 把编译器和库下载到 `~/.cache/gwgo`，不用管理员权限。再运行一次就是更新。

也可以自己从这份源码编 `gw`，要有 Go 1.24 以上：

```sh
go build -o build/gw ./tools/cli
build/gw setup
```

## 做游戏

```sh
gw new my-game --template platformer        # 或者 blank、snake
cd my-game
gw run                                      # 开窗口玩
gw test                                     # 单元测试、按脚本玩一遍、比对基准图
gw pack                                     # build/my-game.gwp，掌机运行的就是它
gw login                                    # 把这台电脑绑定到你的 ABXYS 账号，只要一次
gw preview                                  # 测试、打包，发到你自己的掌机上试玩
gw cards                                    # 掌机不能联网时：认出插在电脑上的卡是哪台掌机的
gw preview --card <编号>                    # 测试、打包，拷进这张卡
```

每条命令都可以加 `--json`；`gw help` 列出全部命令。

## 目录

| 路径 | 内容 |
|---|---|
| `sdk/` | 公开头文件、编进每个游戏的代码、各 ABI 版本的函数清单 |
| `tools/` | `gw`、素材编译器、打包器 |
| `simulator/`、`firmware/` | 桌面运行环境：游戏接口和它背后的系统服务 |
| `templates/` | 项目模板和给 AI 的开发指令（`templates/common/`） |
| `platforms/` | 各类设备的屏幕、按键和内存 |
| `schemas/` | `--json` 结果的 JSON Schema |
| `third_party/` | 字体，照各自的许可 |

## 许可

源码按 [PolyForm Shield License 1.0.0](LICENSE.md) 公开，另加[给游戏的附加许可](ADDITIONAL-PERMISSIONS.zh-CN.md)。简单说：你做的游戏归你，在哪里发布、出售都可以，游戏里不用附我们的声明；不允许的只有一件，用这套软件做和 ABXYS 竞争的平台服务或掌机系统。字体等第三方的部分照[各自的许可](THIRD_PARTY_NOTICES.md)。

## 参与

这个仓库由我们的内部仓库导出，所以这里合并不了 PR，有问题和建议请开 Issue。代码注释里提到的 `docs/*.md` 是内部的设计文档，不在这个仓库里。
