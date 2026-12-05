# ReChanVita changelog

## 0.5 (2026-12-06)

### New
- **HUD Size** and **Combo Text Size** (Options → Display): 75% to 200%.
  HUD Size scales the health bars and the dragon/lives/timer card, each growing
  from its own corner; Combo Text Size scales the hit counter. Saved in
  `settings.ini` (`[display] hud_scale`, `combo_scale`).
- **Custom bubble and LiveArea**: `vita/tools/make_livearea.py` turns your own
  picture into the three LiveArea images; the README explains where to copy
  them.

### Fixed
- **"Multiple .bin/.iso files found" with only one image in `discimage`.**
  Hidden files counted as disc images, for example the `._<name>.bin` copies
  macOS writes next to every file. Hidden files and files under 1 MiB are
  skipped now. If several images remain, the one whose SYSTEM.CNF says
  SLUS-00684 is used. The scan logs every file it considered to `rechan.log`.
- **Vita Buttons could not be changed.** The rows had no Left/Right handling
  and Confirm did nothing. Now Left/Right picks a button (shown as `< Square >`)
  and Cross assigns it, swapping with the action that had it. Moving off the
  row without Cross discards the choice, so scrolling through the list doesn't
  reshuffle the other actions.

## 0.4 (2026-12-02)

### New
- **Vita Buttons** page (Options → Controller Settings → Vita Buttons): map
  Jump, Punch, Kick, Grab, Dive roll, Strafe, Counter and Status display to any
  face button, L, R, Select or either half of the rear touch panel (PS TV:
  L1/R1/L2/R2/L3/R3). Picking a button another action uses swaps the two;
  *Reset to Defaults* restores the original layout. Saved in `settings.ini`.
- **PlayStation button prompts**: new "PlayStation" choice under Button
  Prompts (default on fresh installs), with triangle/circle/cross/square,
  START and SELECT glyphs.
- The left half of the rear touch panel is now an assignable input (unbound by
  default).

### Fixed
- **Crash when going through a door in the Sewers.** Switching songs inside a
  music file decoded the new song while the old one (19 MiB) was still in
  memory, ran the heap out and aborted. The old song is now freed first, and
  running out of memory while loading music leaves the game silent instead of
  crashing.
- **Crash after many level changes (GPU memory leak).** Large world-geometry
  buffers were kept in a reuse pool meant for small effect buffers, so GPU
  memory shrank with every level. Only small buffers are pooled now.
- **Low frame rate around water (Sewers).** Palette-animated water was drawn
  with the slow per-pixel VRAM decode shader, then re-decoded the whole texture
  atlas on every palette write. Water now uses the texture atlas; VRAM writes
  only invalidate texels that actually changed (row by row, per 16-colour
  palette block); palette textures decode through a lookup table; and the
  atlas is updated once per frame instead of before every draw.
- **Menu showing raw text tokens after an update.** The support files in
  `ux0:data/rechan/pc` were only refreshed when one particular source file was
  recompiled. They are now refreshed whenever their content changes.

### Changed
- Controller Settings on Vita: the vibration toggle (the handheld has no
  motor), the PSX configuration presets (they would scramble the Vita Buttons
  mapping) and the controller picture (it showed an Xbox/Switch pad) are gone.
- PS TV: Status display defaults to L2.

## 0.3 (2026-12-01)

First public release.

- vitaGL renderer at 960x544; PSX textures decoded on the CPU into an atlas.
- World geometry built once and kept on the GPU.
- FMV movies decoded on a separate CPU core.
- Handheld controls: rear touch (right half) = strafe, Select = status display.
