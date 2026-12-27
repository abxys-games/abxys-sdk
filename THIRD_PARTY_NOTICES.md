# Third-party components

These parts are not ours and are under their own licenses. The full license texts are next to each component.

| Component | Version | License | Location | What is included |
|---|---|---|---|---|
| [Fusion Pixel Font](https://github.com/TakWolf/fusion-pixel-font) | 2026.11.10 | SIL OFL 1.1, as are the fonts it is built from: Ark Pixel, Galmuri, Cubic 11 (which includes M+ bitmap glyphs under the M+ license) | `third_party/fusion-pixel-font/` | the 12px proportional zh_hans BDF, gzip-compressed, unmodified |
| [Noto Sans SC](https://fonts.google.com/noto/specimen/Noto+Sans+SC) | Google Fonts v41, Medium | SIL OFL 1.1 | `third_party/noto-sans-sc/` | a subset (ASCII, Latin-1 and GB2312), gzip-compressed |

When a game uses one of these fonts, `gw` packs the characters it needs together with the license texts, as the OFL requires. You do not have to do anything.

These are not in this repository but end up in what you build:

| Component | Where it goes | License |
|---|---|---|
| newlib (from the Arm GNU Toolchain 14.3.rel1; 14.2.rel1 on Macs with an Intel chip) | C library functions used by a game, in its package | several BSD-style licenses, see `license.txt` in the toolchain |
| libgcc (same toolchain) | compiler helper functions, in the game's package | GPL-3.0 with the GCC Runtime Library Exception, which allows distributing the result under any terms |
| Go standard library | the `gw` program | [BSD-3-Clause](https://go.dev/LICENSE) |
