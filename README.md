# ABXYS SDK

[简体中文](README.zh-CN.md)

Everything you need to make games for open-source handhelds and publish them on [ABXYS](https://abxys.com): the C SDK, the `gw` command, a desktop runtime for running and testing games without a handheld, and project templates.

The usual way to use it is through an AI coding tool that can run commands on your computer. `gw new` creates a project with an `AGENTS.md` and a `guide/` folder that tell the AI the whole API, the asset formats, the test scripts and the device limits; you say what game you want and play the result.

## Set up

On macOS (Apple chips) or Linux; on Windows, inside WSL2:

```sh
curl -fsSL https://abxys.com/download/gw.sh | sh
```

This puts `gw` in `~/.local/bin`, then runs `gw setup`, which downloads the compilers and libraries to `~/.cache/gwgo`. No administrator rights needed. Run it again to update.

You can also build `gw` from this source, with Go 1.24 or later:

```sh
go build -o build/gw ./tools/cli
build/gw setup
```

## Make a game

```sh
gw new my-game --template platformer        # or blank, snake
cd my-game
gw run                                      # play it in a window
gw test                                     # unit tests, scripted play-throughs, reference screenshots
gw pack                                     # build/my-game.gwp, the file a handheld runs
gw login                                    # bind this computer to your ABXYS account, once
gw preview                                  # test, pack and send the game to your own handhelds
gw cards                                    # no network on the handheld: tell which handheld the card in this computer is from
gw preview --card <number>                  # test, pack and copy the game to that card
```

Every command takes `--json`; `gw help` lists them.

## What is in here

| Path | Contents |
|---|---|
| `sdk/` | public headers, the code compiled into each game, the list of functions in each ABI version |
| `tools/` | `gw`, the asset compiler, the packager |
| `simulator/`, `firmware/` | the desktop runtime: the game API and the system services behind it |
| `templates/` | project templates and the instructions for AI (`templates/common/`) |
| `platforms/` | screen, buttons and memory of each kind of device |
| `schemas/` | JSON Schemas of the `--json` results |
| `third_party/` | fonts, under their own licenses |

## License

The source is available under the [PolyForm Shield License 1.0.0](LICENSE.md) with [additional permissions for games](ADDITIONAL-PERMISSIONS.md). In short: the games you make are yours, to publish or sell anywhere, with no notice of ours in them; what you may not do is use this software to run a service or a handheld system that competes with ABXYS. Fonts and other third-party parts are under [their own licenses](THIRD_PARTY_NOTICES.md).

## Contributing

This repository is exported from our internal one, so pull requests cannot be merged here; please open an issue instead. Comments in the code are in Chinese, and the `docs/*.md` files they mention are internal design notes that are not part of this repository.
