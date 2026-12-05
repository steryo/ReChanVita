# ReChanVita

PS Vita fork of [ReChan](https://github.com/SilverwireGames/ReChan) (MIT), the
C++ reimplementation of *Jackie Chan Stuntmaster*. Upstream is kept as the
`upstream` remote so its fixes can be merged in.

Status (2026-12-06, release 0.5): runs on a handheld PS Vita. The top-level
README.md has install steps and controls. This file is the developer work log:
console requirements, build notes and the test rounds (TEST_ROUND_*.md, test
builds configured with `-DVITA_DEV_TOOLS=ON`).

## Requirements on the console

- PS Vita on HENkaku/Enso (developed against 3.65).
- `libshacccg.suprx` in `ur0:data/` or `ur0:data/external/`. vitaGL compiles the
  Cg shaders at runtime with it. You extract it from **your own** console (for
  example with ShaRKBR33D). Without it the game logs a FATAL line and exits.
- Optional: an overclock plugin (e.g. PSVshell) for the 500 MHz CPU target. The
  game itself only requests Sony's maximum (444/222/222/166). Running overclocked
  raises heat and may shorten hardware lifespan; that choice is yours.

## Build

```sh
cmake -S vita -B build-vita -DCMAKE_BUILD_TYPE=Release
cmake --build build-vita -j
```

Output: `build-vita/ReChanVita.vpk`, title ID `RCHN00684`. Install it with
VitaShell. The data folder stays `ux0:data/rechan` (shared naming with upstream;
changing it would move every tester's data).

## Game data

Game data is **not included and must never be committed to this repository.**
It must come from your own copy of *Jackie Chan Stuntmaster*, NTSC-U,
**SLUS-00684**. PAL is not supported.

Everything lives in `ux0:data/rechan/` (the game `chdir`s there at startup, see
`src/pc/vitaplatform.cpp`). At boot the game only checks that `xc/`, `fe/`,
`tim/` and `license.tim` exist there (`PsxDiscExtractor::AreAssetsPresent`). If
they do, the disc step is skipped entirely. So there are two ways in:

### A. Copy already-extracted data (no disc image on the Vita)

Extract once on a PC with ReChan's own PC build (Windows/Linux): put your disc
image in `discimage/` next to the PC executable, launch it, let it extract.
Then copy these from the PC `rechan/` folder to `ux0:data/rechan/`:

```text
ux0:data/rechan/
|-- fe/
|-- rchars/
|-- rtarget/
|-- scr/
|-- sound/
|-- tim/
|-- xc/
|-- license.tim
|-- license_data.dat
|-- loadanim.con
|-- postdemo.tim
|-- predemo.tim
`-- runfirst.tim
```

That is the complete extraction whitelist (`kWhitelistDirs` /
`kWhitelistRootFiles` in `src/extra/psxdiscextractor.cpp`). Names are lowercase;
the Vita filesystem is case-insensitive anyway.

**Use ReChan's extractor, not a generic ISO tool.** The `.str` movies are
extracted as raw Mode 2 sectors (2336 bytes each, XA sub-header kept). 7-Zip,
`mount` or similar tools give you 2048-byte logical sectors instead. The movie
player accepts that format (`src/radmovie/movieplayer.cpp`), but without the
sub-headers the interleaved XA audio cannot be separated from the video, so
expect silent or broken cutscenes. The movie player logs which format it
detected (`Detected ... sector format`), but only in non-Release builds: plain
`LOG(...)` is compiled out under `NDEBUG`; only `LOG_ALWAYS` reaches
`rechan.log` in Release.

### B. Let the Vita extract from a disc image

Put exactly one image in `ux0:data/rechan/discimage/` (any file name, `.bin` or
`.iso`; `.cue` is ignored). Prefer a raw 2352-byte `.bin` of the data track: a
2048-byte `.iso` has no raw XA sectors, so the movies come out as in case A's
warning. With a multi-track dump, keep only the data track (Track 1), otherwise
the game sees several images and asks you to pick one. The game checks the
serial in `SYSTEM.CNF` and refuses anything other than SLUS-00684. After
extraction `discimage/` can be deleted.

### Folders the game manages itself

- `pc/`: ReChan's own fonts/text/textures, copied from the VPK on every new build.
  Don't copy it by hand.
- `userfiles/`: saves (`jcsSAVE*.sav`, `jcsAUTOSAVE.sav`) and `game.ini`.
- `rechan.log`, `pddi_vita.log`: logs; read these first after any run.

## Controls (PSX pad mapping)

| Vita | PSX | Action |
|---|---|---|
| L | L1 | counter |
| R | R1 | dive roll |
| Select | L2 | status display |
| Rear touch, right half (hold) | R2 | strafe |

## Design decisions so far

- 60 FPS locked with vsync. Game logic stays at the original fixed 30 Hz with
  interpolation. The game's own frame limiter is skipped while vsync is on.
- Renderer: vitaGL (`vendor/libp3d/pddi/vita/`) with hand-written Cg in
  `src/pc/shadersrc_vita.cpp`. vitaGL's GLSL translator was not used because the
  PSX VRAM/CLUT decode needs exact integer math. Move to native sceGxm only if
  measurements show vitaGL draw submission is the core-0 bottleneck.
- 960x544, no MSAA. Cascade shadows forced off (as on Switch).
- Software PS1 STR/MDEC video decode kept (no H.264 transcode).
- Cores: main thread core 0, audio core 1, vitaGL GC core 2, core 3 idle.
- Log lines for perf/memory carry `[CPU-bound]`, `[GPU-bound]`, `[VMEM-bound]`,
  `[RAM-bound]` or `[bandwidth-bound]` tags.

## For testers: what to send back

After a run (or a crash), copy these from the console:

- `ux0:data/rechan/rechan.log` and `ux0:data/rechan/pddi_vita.log`
- any new `ux0:data/psp2core-*.psp2dmp` crash dump
- a photo or screenshot of what the screen showed, and where it stopped

No plugins or other console changes are needed to test, apart from
`libshacccg.suprx` (see above).

## First run on hardware: what to check

1. `pddi_vita.log`: every `program ... built` line, and no `Cg compile FAILED`.
2. Picture correct (matrix order is `mul(v, M)` in Cg; a garbage or mirrored
   picture points there first).
3. `[mem]` lines: vitaGL CDRAM pool low-water mark.
4. Mesh fragment shader cost (two dependent texture reads for 4/8bpp plus
   `discard`, which hurts the GPU's hidden-surface removal).

## Warning: vita-agent-use

An attempt to use vita-agent-use (kernel + SceShell plugins) for remote testing
left a console with many existing kernel plugins unable to boot: SceShell
crashed after the boot warning. It was rolled back by holding **L** at power-on
(skips taiHEN plugins), restoring `ur0:tai/config.txt` and deleting the plugins.
Root cause was not established. The plugin build had needed
`-Wl,--defsym=__sce_headroom=0x1000` to link, and the console's config also loads
NeoVitaDB's `vdb_daemon.suprx` (updated 2026-11-24), which has a public report
of random shutdowns. Don't install it again on that console without a plan for
isolating the cause. Back up `config.txt` first, always.

## Before any public release

- Check the licence of the fonts shipped in `pc/` (Europa Grotesk).
- Make sure no extracted game files, disc images or logs containing them are
  committed. Suggested `.gitignore` entries: `build-vita/`, `*.bin`, `*.iso`,
  `*.cue`, `discimage/`, and the asset folders **anchored to the repo root**
  (`/fe/`, `/rchars/`, `/rtarget/`, `/scr/`, `/sound/`, `/tim/`, `/xc/`).
  Unanchored `fe/` would also ignore the source folder `src/fe/`.
