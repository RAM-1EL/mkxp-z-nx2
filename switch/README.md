# mkxp-z NX2

**Play RPG Maker XP, VX and VX Ace games, Pokémon fangames included, on a Nintendo Switch 2 running kaiHEN.**

mkxp-z NX2 is an unofficial port of [mkxp-z](https://github.com/mkxp-z/mkxp-z), the open-source RPG Maker engine
that many fangames already ship with on PC. It runs on the Switch 2 itself: native Ruby 3.3 with YJIT (Ruby's JIT
compiler, through kaiHEN's JIT support), OpenGL ES rendering, and a game list made for the console.

> **Status: beta.** Many games are playable, others are untested. See the [games list](/.github/README.md#games-that-work),
> and please report what you find (see [Reporting a bug](#reporting-a-bug)).

This project is not affiliated with mkxp-z's authors, Nintendo, Game Freak, The Pokémon Company, Enterbrain or
Gotcha Gotcha Games. **No game is included or downloadable here: you bring your own copies, downloaded from their
creators.**

## Requirements

- A **Nintendo Switch 2** running **[kaiHEN](https://github.com/ouncebrew/kaihen)** (homebrew loader with JIT).
  The Switch 1 is not supported.
- A microSD card with room for your games (a fangame is usually 300 MB to 2 GB).

## Install

1. Download `mkxp-z-nx2-<version>.zip` from the releases page.
2. Copy its contents to the root of the SD card. You get:
   ```
   switch/mkxp-z-nx2.nro      the app
   mkxp/games/                your games go here
   mkxp/fonts/                extra fonts (optional, see below)
   ```
3. Put at least one game in `mkxp/games/` (next section), then start **mkxp-z NX2** from the homebrew menu.

On first launch the app creates `sdmc:/mkxp/config.ini` (settings), `logs/`, `saves/` and `system/`. Everything
it writes stays inside `sdmc:/mkxp/`.

## Adding a game

Each entry of `sdmc:/mkxp/games/` is one game, in one of these forms:

- **a folder** holding the game's files, with `Game.ini` directly inside;
- **a `.mkxpz` or `.zip` archive** of that folder's contents (`Game.ini` at the root of the archive).

Tips:

- Archives are the easiest to copy. Make them **uncompressed** ("store" in 7-Zip): they load faster, and the
  Switch reads them in place without unpacking.
- `Game.exe`, `.dll` files and other Windows programs are not needed and can be left out.
- Encrypted RPG Maker archives (`Game.rgssad`, `.rgss2a`, `.rgss3a`) work as they are.
- Many fangames include a self-updater. It is switched off on the Switch (it would download the PC version):
  update a game by replacing it with its new version.

### Fonts

Fonts in a game's own `Fonts/` folder are used automatically. Some older games expect fonts that are installed on
every Windows PC (Arial, Tahoma, Verdana...). They cannot be shipped here: if a game needs one, copy the `.ttf`
from your own PC (`C:\Windows\Fonts`) to `sdmc:/mkxp/fonts/`. The log names the missing fonts (see below).

## The game list

The app opens on a carousel of your games, with their cover and whether a save exists.

| Button | Action |
|---|---|
| Left / Right (D-pad or stick) | choose a game |
| L / R | jump five games |
| A | play |
| Y | show the game's next possible cover |
| + | quit |
| Touch screen | tap a cover to select it, tap it again to play; swipe to scroll |

Covers are picked from the game's title images. When none fits, the app captures the screen the first time you
press A in the game (usually on its title screen), or you can choose the current screen as the cover from the
in-game menu below. Covers and titles are kept in `sdmc:/mkxp/system/nx2/`, so the list shows at once next time.

## In the game

The game uses the usual controller layout: **A** confirms, **B** cancels or opens the menu, the D-pad or left
stick moves. X, Y, L, R and the stick clicks are RPG Maker's other keys (as on a PC controller with mkxp-z).

**The − button opens the NX2 menu**, over the game:

- **Keyboard keys** (F1-F12, letters, Enter, Shift...): send one to the game, or assign it to a button for this
  game only (for games that ask for a key the controller does not have).
- **FPS counter**, shown in the top-left corner.
- **Use this screen as the game's cover** in the game list.
- **Back to the game list** (asks first: unsaved progress is lost).

Games that restart themselves (F12 soft reset in Pokémon Essentials) restart straight into the same game.

### Saves

Saves are written to `sdmc:/mkxp/saves/<game>/`. The game folder or archive itself is never changed, so a game
can be updated or removed without touching its saves. A save from the PC version can often be continued by copying
it to the same place (same file name and sub-folder as the game uses on PC).

## Settings

`sdmc:/mkxp/config.ini` (created on first launch, comments inside):

| Setting | Values | Default |
|---|---|---|
| `scaling` | `sharp`, `integer`, `nearest`, `linear`, `bicubic`, `lanczos` | `sharp` (crisp pixels, fills the screen) |
| `yjit` | `on` / `off` | `on` (faster Ruby) |
| `trace` | `on` / `off` | `off` (detailed log, slower: for bug reports) |
| `menu` | a button name, or `none` | `MINUS` |

Under `[keys]` (every game) or `[keys.<game>]` (one game), `BUTTON = Key` makes a button send a keyboard key,
for example `ZL = F5`. The − menu writes these lines for you.

## Reporting a bug

1. Set `trace = on` in `sdmc:/mkxp/config.ini`.
2. Play until the problem happens.
3. Open an issue with: the game's name and version, what happened and when, and the two files
   `sdmc:/mkxp/logs/mkxp.log` and `mkxp-err.log` (copy them before relaunching the game: the next launch
   overwrites the previous ones, kept as `-prev`).

Please never attach or link game files to an issue.

## Safety

- The app writes only inside `sdmc:/mkxp/`. It has no access to the console's system memory (NAND): every build
  is checked by [`switch/tools/nand-guard.sh`](tools/nand-guard.sh), which refuses a program that links any
  function able to write to the NAND, system saves or system settings.
- No network: games' online features, updaters and web links do nothing.
- No game, key or firmware file is included or downloaded.

## How this port is made

The code of this port (everything under `switch/`, and the changes marked `__SWITCH__` in mkxp-z's sources) was
written with **Claude**, Anthropic's AI model, under the direction of **RAMIEL**, who tests every change on a
Switch 2 before it is kept. Each problem found in a game is logged with its cause and fix in
[`COMPAT.md`](COMPAT.md) (in French), and each commit explains what it changes and why.

That means two things. The port works on the games listed as playable, tested on real hardware. And, like any
young project, it certainly has bugs nobody has met yet: reports, reviews and fixes from developers who know
mkxp-z, RPG Maker or the Switch are very welcome.

## Building from source

You need devkitPro's devkitA64 with **ounce-devkit** (libounce, and its `portlibs/switch2`: OpenGL ES, SDL2,
kaiHEN's JIT library), meson and ninja, a host Ruby, and Rust (rustup) for YJIT.

```
# 1. Ruby 3.3 + YJIT for the Switch 2 (see switch/ruby-nx/README.md)
cd switch/ruby-nx
git clone --depth 1 --branch v3_3_10 https://github.com/ruby/ruby.git ruby
(cd ruby && ./autogen.sh)
./build-ruby.sh
./install-prefix.sh
cd ../..

# 2. The engine and the NRO (nand-guard runs before elf2nro)
switch/native/build.sh all
# -> switch/native/mkxp-z-nx2.nro
```

Where things are:

| Path | What |
|---|---|
| `switch/native/` | the NRO: build script, Makefile, game list (`nx_picker.h`), SD-card helpers, game file system |
| `switch/nx_compat.rb` | fixes for games written for Windows and older Ruby, applied before the game's scripts |
| `switch/nx_keys.rb` | the − menu, FPS counter, cover capture |
| `switch/nx_trace.rb`, `switch/tools/` | trace mode and the tools that read its logs |
| `switch/patches/` | patches for mkxp-z's dependencies (PhysFS, OpenAL, libsndfile, Ruby) |
| `switch/ruby-nx/` | Ruby for the Switch 2 (patches, compatibility layer, build scripts) |
| `switch/COMPAT.md` | test log: every game tried, every bug, its cause and fix |

The `switch/build.sh`, `switch/frontend.c` and `switch/meson-switch2.txt` files belong to an earlier build on
mkxp-z's libretro core (Ruby as WebAssembly), slower and kept for reference.

## Credits and licenses

- **[mkxp-z](https://github.com/mkxp-z/mkxp-z)** by Struma, Splendide Imaginarius and contributors, based on
  **mkxp** by Ancurio: the engine. GPL-2.0 (see `COPYING`); this port is under the same license.
- **[kaiHEN](https://github.com/ouncebrew/kaihen)** and **ounce-devkit / libounce**: homebrew and JIT on the
  Switch 2.
- **devkitPro** and its portlibs; **Ruby** (Ruby license / BSD-2-Clause); SDL2, SDL_image, SDL_ttf, PhysFS,
  OpenAL Soft, libsndfile, FreeType, HarfBuzz, pixman and the other libraries mkxp-z uses, under their own licenses.
- **[mkxp-z for Switch](https://github.com/GQster/mkxp-zSwitchPort)** by GQster and its forks (eonlynx's mkxp-z-nx,
  C0D-3's Infinite Fusion port): ideas for the loading screen, gentler garbage collection and touch in the game list.
  C0D-3 also helped with the Infinite Fusion fixes of v0.2.2 (download question, time counted in the wrong unit).
- The **Pokémon Essentials** community and the creators of the fangames this port was tested with.
