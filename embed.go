// Package gwgo 把 SDK 和 Host Runtime 的源码嵌进 gw，所以 gw 是一个独立的可执行文件，
// 在任何目录都能编译和运行游戏，不需要 gwgo 仓库。
package gwgo

import "embed"

// Sources 是编译游戏所需的全部 C 源码：sdk/include、sdk/src、simulator，以及 Host Runtime 与固件共用的
// 可移植运行时（firmware 下的平台接口、gw_api 的实现、系统服务）。公开库里这些目录只有编译游戏用到的文件。
//
//go:embed sdk/include sdk/src simulator firmware/hal firmware/runtime firmware/services
var Sources embed.FS

// ExtraSources 是只有 gwgo 仓库里才有的源码（embed_launcher.go），gw 把它们和 Sources 解到同一个目录。
var ExtraSources []embed.FS

// Templates 是 gw new 用的项目模板：common 里的文件复制到每个新项目，其他目录各是一个模板。
//
//go:embed all:templates
var Templates embed.FS

// Platforms 是各平台的设备描述文件（platforms/<平台>/profile.json）：屏幕、按键、游戏可用的内存。
//
//go:embed platforms/*/profile.json
var Platforms embed.FS

// SDKFonts 是随 SDK 提供的字体（third_party/ 下，带许可证原文）。游戏在 assets/ 里放 NAME.sdkfont 引用它们，
// gw 只把用到的字形打进游戏包（tools/assets/font.go）；noto-sans-sc 是系统界面的平滑字（tools/assets/uifont.go）。
//
//go:embed third_party/fusion-pixel-font third_party/noto-sans-sc
var SDKFonts embed.FS
