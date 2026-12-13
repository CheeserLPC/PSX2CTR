# PSX2CTR — Game-Agnostic PS1 → New 3DS Static Recompilation SDK

Seeded from `mgs1-3ds` commit `776520d` and generalized into **PSX2CTR**, a clean, game-agnostic PS1 → New 3DS static recompilation SDK.

## Core Capabilities
- **CPU & GTE:** R3000A → C static lifter (`tools/lift_ps1.py` with automatic `.text` boundary detection), `ps1_cpu.h`, `ps1_gte.c`, `PS1_INLINE_MEM` fast-paths, unaligned load/store helpers (`ps1_lwl`/`ps1_lwr`/`ps1_swl`/`ps1_swr`).
- **Overlay Lifter & Deduplication:** `tools/lift_overlays.py` (native `PS-X EXE` overlay header parsing, pluggable entry discovery via `generic` / `mgs_chara` / `manifest`, tail-jump stub support, multi-`load_addr` runtime switching, `--prefix`, and cross-overlay identical function deduplication).
- **ISO/BIN Extractor & Frustum Widener:** `tools/extract_psx_iso.py` (2352-byte MODE2 BIN & 2048-byte ISO, `SYSTEM.CNF` auto-boot EXE detection, `--extract-dir` & glob extraction), `tools/patch_frustum.py` (generic GTE `RTPT`/`RTPS` frustum widener).
- **GPU (PICA200 / citro3d):** `pal_gfx.c` (OT walker, vertical & horizontal double-buffering, pre-OT VRAM background flush, VRAM/CLUT texture cache, ABR semi-transparency, framebuffer post-FX ping-pong pool, 16-bit & 24-bit VRAM blit, configurable Hor+ 5:3 widescreen, 4:3 pillarbox + Stretch toggle, native `800×240` wide 2D mode when 3D slider is off via `enable_800px_2d`, hardware stereoscopic 3D with GTE depth-cache fallback, optional `enforce_fps_cap`, gated per-game heuristics + `ps1_game_hook_gpu_prim()`).
- **Audio:** `pal_audio.c` (24-voice ADPCM SPU + hardware-accurate reverb + ADSR2 + PS1-accurate same-cycle non-looping `KON`-over-`KOFF` priority + CD-XA streaming + Red Book CDDA `.cue` TOC / 44.1 kHz stereo PCM via `ndsp`, configurable `audio_gain_q8` defaulting to +0 dB).
- **MDEC / FMV:** `pal_mdec.c` (multithreaded New 3DS AAN IDCT, 16-bit & 24-bit RGB output, DMA IRQ3 dispatch, subword DPCR/DICR, 2x CD STR pacing).
- **BIOS, MMIO & Hooks:** Dynamic PsyQ `B0:0x19` (`HookEntryInt`) IRQ callback table tracking, `B0:0x12/13` & `B0:0x15/16` (`PAD_init`/`PAD_dr`) controller BIOS calls, cooperative TCB/TCBH fiber threading (including `ChangeTh` to thread 0), configurable multi-disc CD-ROM & disc-swap primitive, `ps1_game_hooks.h`, and `PalConfig`.
- **Storage, Input, UI & Packaging:** `pal_memcard.c` (2x `.mcr`), `pal_pad.c`, `pal_ui.c` (themeable 320x240 bottom-screen UI with 1–4 disc selector, `LOADING...` watchdog, FPS header, `DISPLAY` 4:3/Stretch toggle for non-Hor+ games, pluggable font hooks, touch widgets), `platform/3ds/core.mk`, `tools/make_cia.py`, `tools/test_citra.ps1`.

## Refactoring Progress

### [x] Phase 1 — Parameterize Python Tooling (`tools/`)
- [x] `lift_mgs.py` → `lift_ps1.py`: default `text_start`/`text_end` from PS-X EXE header, removed hardcoded MGS1 seed, added `--config`, `--extra-funcs`, and `--funcs-per-chunk`.
- [x] `lift_overlays.py`: pluggable `--entry-mode` (`generic`, `mgs_chara`, `manifest`), `--config`, `--extra-funcs`, `--no-dedup` (cross-overlay deduplication on by default), and per-overlay `load_addr`.
- [x] `extract_mgs.py` → `extract_psx_iso.py` (removed MGS1-specific `extract_overlays.py`): Mode 2/2352 BIN + 2048 ISO + `SYSTEM.CNF` auto-detection.
- [x] `patch_widescreen.py` → `patch_frustum.py`: generic GTE `RTPT`/`RTPS` frustum-culling widener.
- [x] Parameterized `make_cia.py` and `test_citra.ps1` via CLI args / `game_config.json`.

### [x] Phase 2 — Decouple Remaining MGS1 Addresses from `runtime/`
- [x] Removed `mgs_addrs.h` and all hardcoded MGS1 addresses/paths from `ps1_mmio.c`, `ps1_bios.c`, `ps1_mem.c`, `ps1_overlay.c`, and `ps1_main.c`.
- [x] Implemented `B0:0x18` (`ResetEntryInt`) & `B0:0x19` (`HookEntryInt`) dynamic PsyQ IRQ callback tracking + `C0:03` node unlink.
- [x] Wired `PalConfig` (`disc_path_fmt`, `disc_count`), `ps1_cd_swap_disc()`, `Ps1ExeDesc` multi-EXE boot/overlay switching, and `runtime/ps1_game_hooks.h`.

### [x] Phase 3 — Generalize `platform/3ds/` PAL & Bottom-Screen UI
- [x] Wired `platform/3ds/include/pal_config.h` across `pal_memcard.c`, `pal_main.c` (including weak default `pal_get_config()` & `DEBUG_LOG=1` SD logging), `pal_pad.c`, `pal_gfx.c`, and `pal_ui.c`.
- [x] Renamed `pal_disc_ui.c` → `pal_ui.c` with `PalUiTheme`, 1–4 disc selector, built-in 5x7 fallback font, `ps1_game_hook_ui_*` custom font hooks, and touch-widget registration.
- [x] Gated MGS1-specific GPU heuristics and Hor+ 5:3 widescreen in `pal_gfx.c` behind `PalConfig` flags + `ps1_game_hook_gpu_prim()`.
- [x] Converted `platform/3ds/Makefile` → reusable `platform/3ds/core.mk` supporting single-EXE, separate per-EXE, and unified multi-EXE builds (`-O3` runtime/recomp, `-Os` overlays, `DEBUG_LOG=1`), and synced `template/`.

### [x] Phase 4 — Validation
- [x] **4.1 MGS1 Regression Validation:** Built `mgs1-3ds-recomp` against `ps1-recomp-3ds/platform/3ds/core.mk` using `mgs_game_hooks.c` (retaining only MGS1 addresses, font loader, and HUD patches in `mgs1-3ds-recomp`). Verified Disc 1 & Disc 3 boot, dynamic `HookEntryInt`, GPU rendering, overlay activation, disc swapping, memory card saves/loads, and identical performance in Citra + hardware.
- [x] **4.2 Second PsyQ PS1 Game (Resident Evil USA, `SLUS_001.70`):** Brought up `re1-3ds` using `template/` with zero game-specific runtime hacks. Validated automatic `HookEntryInt` IRQ detection, 12 `PS-X EXE` multi-slot overlays (`0x800E0000` & `0x80105400`), FMV playback, `B0:15/16` controls, vertical double-buffering + pre-rendered VRAM backgrounds, 30 fps pacing, and 4:3/Stretch display toggle on real New 3DS hardware.

### [x] Phase 5 — Stereoscopic 3D & 800px Wide 2D Display
- [x] Enable 3DS stereoscopic top-screen dual-eye rendering (`gfxSet3D(true)`, left/right `C3D_RenderTarget` + 3D slider depth via `osGet3DSliderState()`, zero overhead when slider is off).
- [x] Add per-vertex GTE `SZ`/`H` depth capture (`ps1_gte.c`), depth-cache fallback for 2D-in-3D elements, and hardware PICA200 vertex shader stereo shift (`vshader.v.pica`), keeping 2D HUD/menus/FMVs locked at screen plane.
- [x] Add opt-in `enable_800px_2d` native `800×240` wide 2D mode gated on the 3D slider being off (with Old 2DS guard and seamless transition back to `400×240` stereo 3D when raised).

### [x] Phase 5.5 — Universal Runner, 3-Way `.p2c` Split & Cryptographic OTA (`v0.1.0-beta` – `v0.1.2-beta`)
- [x] Implement 3-way split architecture (`BUILD_MODE=runner | payload | hooks`) with Luma3DS `MEMOP_MAP` RX mapping, direct-`BL` import patching, boot-only EXE streaming, and `tools/p2c_pack.py`.
- [x] Build Universal Runner (`runner.cia` 178 MB `SystemModeExt` + `runner.3dsx` 124 MB) with Game Picker (`sdmc:/psx2ctr/<game_id>/`) and ABI v1.1 (`pal_ui_register_widget` / `pal_ui_redraw_widgets`) & ABI v1.2 (`pal_get_3d_slider`).
- [x] Implement on-demand cryptographic OTA updater (`pal_ota.c`, `pal_ed25519.c`, `tools/ota_sign.py`) using TLS 1.2/1.3 (`libcurl` + `mbedtls`), RFC 8032 Ed25519 manifest signatures, SHA-256 verification, and `am:net` CIA self-install.
- [x] **Third Game Validation (Spyro the Dragon USA, `SCUS-94228`):** Validated 3-way split/OTA delivery, 60 FPS load-time render detour in `hooks.p2c`, WAD overlay lifting/deduplication, Hor+ widescreen, stereo 3D, and non-looping SPU `KON`-over-`KOFF` priority on real New 3DS hardware.

### [ ] Phase 6 — Original 3DS (Old 3DS / 2DS) Support
Enable feasible PS1 titles to run on **Original 3DS / 2DS** (268 MHz dual-core ARM11, 128 MB FCRAM, no ZL/ZR/C-Stick):
- [ ] **Build & Runtime Detection (`core.mk`, `pal_main.c`):** Make `-DNEW3DS` optional (e.g. `TARGET_MODEL ?= new3ds|old3ds`), safely gate `osSetSpeedupEnable(true)` / L2-cache assumptions, and detect hardware model at runtime (`APT_CheckNew3DS()` / `osGetSystemInfo()`).
- [ ] **Dual-Core Thread Scheduling (`ps1_mmio.c`, `pal_mdec.c`):** Adapt CD prefetch and MDEC worker thread affinities/priorities for 2-core Old 3DS (1 app core + 1 sys core via `APT_SetAppCpuTimeLimit(30)`), falling back gracefully to cooperative or lightweight worker scheduling when only 1 app core is available.
- [ ] **Memory & Code-Size Budget (`core.mk`, `pal_gfx.c`, `pal_audio.c`):** Add a low-RAM profile for Old 3DS (~64–80 MB app memory limit): smaller CD prefetch chunk cache, reduced wavebuf/texture-cache footprint, and `-Os` / function-splitting options for large lifted binaries.
- [ ] **Input & Bottom-Screen Fallbacks (`pal_pad.c`, `pal_ui.c`):** Provide built-in opt-in bottom-screen touch buttons or chord mappings for missing `L2`/`R2` (`ZL`/`ZR`) and `L3`/`R3` / right-stick inputs on Old 3DS.
