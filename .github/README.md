# mkxp-z NX2

**RPG Maker XP, VX and VX Ace games, Pokémon fangames included, on a Nintendo Switch 2 running
[kaiHEN](https://github.com/ouncebrew/kaihen).** Unofficial port of [mkxp-z](https://github.com/mkxp-z/mkxp-z).
Beta.

**[Download](https://github.com/RAM-1EL/mkxp-z-nx2/releases) · [Install guide](/switch/README.md) · [Report a problem](https://github.com/RAM-1EL/mkxp-z-nx2/issues)**

No game is included: bring your own copies, downloaded from their creators.

## Games that work

Played on a Switch 2, well past the start (story, battles, saving and loading), with no blocking problem left:

| Game | Version tested | Notes |
|---|---|---|
| Pokémon Xenoverse | | Played to the endgame; a PC save continued fine |
| Pokémon Insurgence | 2.0.3 | |
| Pokémon Uranium | 1.4.1 | |
| Pokémon Reborn | 19.5.0 | |
| Pokémon Rejuvenation | 14.0.27 | |
| Pokémon Infinite Fusion | | |
| Pokémon Hero Legacy | 3.1a | |
| Pokémon Radiant Topaz | 1.0.0 | |
| Pokémon Tectonic | | Short freeze on autosave |
| Pokémon Project Revival | 1.1.7 | |
| Pokémon Zeta | 1.5.5.2 | |
| Pokémon Empyrean | 1.1 | ~11 s black screen at start, as on PC |
| Pokémon Reforged Bronze | | |
| Pokémon Solar Light & Lunar Dark | | Small stutters while walking |
| Pocket Mirror | 1.3 | |
| The Witch's House | 1.09a | |

Games only tried at the start, untested ones and unsupported ones: [switch/GAMES.md](/switch/GAMES.md).

## Your game isn't listed?

Every fangame is different: each one changes the engine in its own way, and some rely on Windows-only tricks
the Switch doesn't have. So support is **case by case**: a game that is not listed may work perfectly, or may need
a fix in the port.

Try it, and **[open an issue](https://github.com/RAM-1EL/mkxp-z-nx2/issues)** either way, with the game's name and version: "it works" reports
are as useful as bug reports. For a bug, add the two log files `sdmc:/mkxp/logs/mkxp.log` and `mkxp-err.log`
(details in the [guide](/switch/README.md#reporting-a-bug)). Never attach or link game files.

## Credits

mkxp-z NX2 stands on the work of many people. Thank you all.

**Engine**
- [mkxp-z](https://github.com/mkxp-z/mkxp-z): Splendide Imaginarius, Struma, 刘皓 (whose libretro core, mkxp-z PR #255,
  this port started from), Wayward Heart, Snowdream and [every contributor](/AUTHORS).
- [mkxp](https://github.com/Ancurio/mkxp): Amaryllis Kulla (Ancurio), the original open-source RGSS engine.
- [Ruby](https://www.ruby-lang.org/): Yukihiro Matsumoto and the Ruby core team; YJIT by Shopify's Ruby
  infrastructure team, built with [Rust](https://www.rust-lang.org/).

**Switch 2 homebrew**
- [kaiHEN](https://github.com/ouncebrew/kaihen), [ounce-devkit](https://github.com/ouncebrew/ounce-devkit),
  libounce and OunceVK: [Ouncebrew](https://github.com/ouncebrew), who made homebrew and JIT on the Switch 2
  possible.
- [devkitPro](https://devkitpro.org/) (devkitA64, portlibs, switch-tools) and [switchbrew](https://github.com/switchbrew)
  (libnx, which libounce follows).
- The [mkxp-z Switch port](https://github.com/GQster/mkxp-zSwitchPort) by GQster and its forks by
  [eonlynx](https://github.com/eonlynx/mkxp-z-nx) and
  [C0D-3](https://github.com/C0D-3/Switch-and-Switch2-InfiniteFusion-InfiniteFusion2): ideas for the loading screen,
  gentler garbage collection and touch in the game list. C0D-3 also helped with the Infinite Fusion fixes of v0.2.2
  (download question, time counted in the wrong unit).

**Libraries in the app** (each under its own license)
SDL2, SDL2_image and SDL2_ttf (Sam Lantinga and the SDL team), [SDL_GameControllerDB](https://github.com/mdqinc/SDL_GameControllerDB),
PhysicsFS and TheoraPlay (Ryan C. Gordon), OpenAL Soft (Chris Robinson), libsndfile, mpg123, FluidSynth,
Ogg, Vorbis, Opus, FLAC and Theora (Xiph.Org Foundation), FreeType, HarfBuzz, pixman, libpng, libjpeg, libwebp,
zlib, bzip2, uchardet, GNU libiconv and libidn, Boost, stb (Sean Barrett), PicoSHA2, Mesa (EGL, OpenGL ES),
and the Liberation fonts (Red Hat) and WenQuanYi Micro Hei.

**Games**
- [Pokémon Essentials](https://github.com/Maruno17/pokemon-essentials): Poccil (Peter O.), Maruno and contributors,
  the framework most of these games are built on.
- The creators of every fangame and RPG Maker game listed above: the games are theirs, this app only runs them.
  Pokémon is © Nintendo, Game Freak, Creatures and The Pokémon Company; RPG Maker is © Gotcha Gotcha Games
  (formerly Enterbrain). This project is not affiliated with any of them.

---

Made with Claude (Anthropic's AI model) by RAMIEL, tested on a Switch 2: see
[how this port is made](/switch/README.md#how-this-port-is-made). GPL-2.0, like mkxp-z.
The original mkxp-z README is [here](/README.md).
