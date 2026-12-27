// Package gwgo embeds the source of the SDK and the Host Runtime in gw, so gw is a single executable that
// compiles and runs games in any directory, without the gwgo repository.
package gwgo

import "embed"

// Sources is all the C source needed to compile a game: sdk/include, sdk/src, simulator, and the portable
// runtime that the Host Runtime shares with the firmware (the platform interface, the implementation of gw_api
// and the system services under firmware). In the public repository these directories hold only the files that
// compiling a game uses.
//
//go:embed sdk/include sdk/src simulator firmware/hal firmware/runtime firmware/services
var Sources embed.FS

// ExtraSources is source that exists only in the gwgo repository (embed_launcher.go). gw unpacks it into the
// same directory as Sources.
var ExtraSources []embed.FS

// Templates holds the project templates for gw new: the files in common are copied into every new project, and
// each other directory is one template.
//
//go:embed all:templates
var Templates embed.FS

// Platforms holds the device profile of each platform (platforms/<platform>/profile.json): the screen, the
// buttons and the memory available to a game.
//
//go:embed platforms/*/profile.json
var Platforms embed.FS

// SDKFonts holds the fonts that come with the SDK (under third_party/, with the text of their licenses). A game
// refers to them with NAME.sdkfont files in assets/, and gw puts only the glyphs in use into the game package
// (tools/assets/font.go). noto-sans-sc is the smooth text of the system UI (tools/assets/uifont.go).
//
//go:embed third_party/fusion-pixel-font third_party/noto-sans-sc
var SDKFonts embed.FS
