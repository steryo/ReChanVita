<table align="center">
<tr>
<td valign="middle">

# ReChanVita
**ReChanVita** is a PlayStation Vita port of [ReChan](https://github.com/SilverwireGames/ReChan),
the C++ reimplementation of **Jackie Chan Stuntmaster**.

### To use this port:
* You **must own a legal copy** of *Jackie Chan Stuntmaster* (NTSC-U, **SLUS-00684**).
* You must dump your own disc. No game data is included here, and none is provided.
* All rights to the original game, assets and intellectual property belong to their respective owners.

<br>
<img src="https://img.shields.io/badge/version-0.4-blue" />
<img src="https://img.shields.io/badge/platform-PS%20Vita-lightgrey" />
<img src="https://img.shields.io/badge/license-MIT-green" />
</td>

<td align="center" valign="middle" width="256">
<img src="res/rechanlogo512.png" width="256">
</td>
</tr>
</table>

## Status (0.4)

* Hub and levels run at 60 FPS most of the time. Busy fights with several
  characters on screen, and Sewers areas with several animated water
  surfaces, can still drop below 60.
* Rendering runs through [vitaGL](https://github.com/Rinnegatamante/vitaGL),
  at 960x544.
* PSX textures are decoded on the CPU into a texture atlas.
* World geometry is built once and kept on the GPU.
* FMV movies are decoded on a separate CPU core.
* Tested on the handheld Vita. PS TV with a DualShock is supported in the code
  but has not been tested yet.

Changes per release: [CHANGELOG.md](CHANGELOG.md).

## Requirements

* A PS Vita or PS TV with homebrew enabled (HENkaku / Ensō, taiHEN).
* `libshacccg.suprx` (the shader compiler) in `ur0:data/` or `ur0:data/external/`,
  extracted from your own console. The port compiles its shaders on first launch
  and caches them in `ux0:data/rechan/shadercache/`.
* Your own dump of the game disc (`.bin` + `.cue`), made from a disc you own,
  for example with [redumper](https://github.com/superg/redumper).

## Installation

1. Install `ReChanVita.vpk` from the [Releases](../../releases) page with VitaShell.
2. Copy your disc dump (`.bin` + `.cue`) to `ux0:data/rechan/discimage/`.
3. Start ReChanVita. The first launch prepares the game assets from your disc
   image and compiles the shaders, so it takes longer than later launches.

## Controls

| PS Vita (handheld)            | PS TV (DualShock)     | Action                          |
|-------------------------------|-----------------------|---------------------------------|
| Left stick / D-pad            | Left stick / D-pad    | Move                            |
| Cross                         | Cross                 | Jump / menu confirm             |
| Square                        | Square                | Punch                           |
| Triangle                      | Triangle              | Kick                            |
| Circle                        | Circle                | Grab / menu back                |
| L                             | L1                    | Counter                         |
| R                             | R1                    | Dive roll                       |
| Rear touch, right half (hold) | R2 (hold)             | Strafe                          |
| Select                        | L2                    | Status display                  |
| Start                         | Start                 | Pause menu                      |

The handheld has no L2/R2, so Strafe moves to the rear touch panel and Status
display to Select. The PlayStation game never used Select.

These are the defaults. **Options → Controller Settings → Vita Buttons** remaps
every gameplay action to any face button, L, R, Select or either half of the
rear touch panel (PS TV: L1/R1/L2/R2/L3/R3). Picking a button that another
action uses swaps the two. On a PS TV the default for Status display is L2.

## Building from source

Requires [VitaSDK](https://vitasdk.org/) and CMake 3.16 or newer.

```bash
cmake -S vita -B build-vita
cmake --build build-vita -j
```

The VPK is written to `build-vita/ReChanVita.vpk`. The PC build of upstream
ReChan is unchanged; see [docs/BUILDING.md](docs/BUILDING.md).

## Logs

The port writes `ux0:data/rechan/rechan.log` and `ux0:data/rechan/pddi_vita.log`
(frame timing, memory). Attach both when you report a problem.

## Credits

* [ReChan](https://github.com/SilverwireGames/ReChan) by SilverwireGames: the
  reimplementation this port is built on.
* [vitaGL](https://github.com/Rinnegatamante/vitaGL) by Rinnegatamante.
* [VitaSDK](https://vitasdk.org/) and the Vita homebrew community.

## Legal and Asset Notice

ReChanVita is an unofficial, free, non-commercial port of ReChan. It is not
affiliated with, endorsed by, sponsored by, or approved by any original
developer, publisher, license holder, or rights holder.

The release package contains the ReChanVita executable and the support files
ReChan ships for its own frontend (text, fonts, textures). **No original game
assets, disc images, ROMs, original game executables, videos, music, voice
clips, textures, models, levels, or other copyrighted PlayStation game data are
included or distributed with ReChanVita.** The disc image is supplied by the
user from their own legally obtained copy, and its assets are prepared locally
on the user's console.

*Jackie Chan Stuntmaster* and all related trademarks, copyrights, characters,
names, logos, assets, and game data remain the property of their respective
rights holders. Third-party libraries and assets included with ReChanVita remain
subject to their respective licenses.

## License

MIT License, as in upstream ReChan (see [LICENSE](LICENSE)). It applies only to
this codebase, not to the original game or its assets.
