# PSX2CTR

**PSX2CTR** is a game-agnostic **PlayStation 1 (PS1) → New Nintendo 3DS** static recompilation SDK. It lifts original PS1 MIPS R3000A + GTE binaries into portable C11 and links them against a hardware-accelerated New 3DS Platform Abstraction Layer (PAL) powered by `libctru`, `citro3d` (PICA200), and `ndsp`.

---

## Purpose & Scope

PS1 emulation on the Nintendo 3DS is fundamentally constrained by the ARM11 CPU when running dynamic interpreters or JITs alongside software rasterizers. **PSX2CTR** takes the static recompilation approach:

- **Ahead-of-time MIPS → C translation** compiled natively by `arm-none-eabi-gcc` (`-O3` for core/runtime, `-Os` for overlays) with inline 2 MB RAM fast-paths.
- **Native PICA200 GPU rendering** instead of software PS1 rasterization, enabling full-speed 3D rendering, optional 5:3 Hor+ widescreen, and hardware stereoscopic 3D.
- **Zero copyrighted assets included:** PSX2CTR provides only the lifter toolchain, PS1 hardware/BIOS runtime, 3DS PAL, and project templates. Individual game repositories consume PSX2CTR as a submodule and require the user's own legally dumped `.bin`/`.cue`/`.iso` disc images at build time.
- **Target Hardware:** Primarily tuned and validated on **New Nintendo 3DS / New 2DS XL** (804 MHz L2-enabled quad-core ARM11 + ZL/ZR + C-Stick), with **Original Nintendo 3DS / 2DS** support planned on the roadmap for lightweight PS1 titles (see [SDK_ROADMAP.md](SDK_ROADMAP.md)).

---

## Core Features

### CPU, GTE & Static Lifter (`tools/lift_ps1.py`, `runtime/`)
- **R3000A → C Lifter:** Translates PS-X EXEs with automatic `.text` boundary detection, branch-delay slot handling, unaligned load/store helpers (`ps1_lwl`/`ps1_lwr`/`ps1_swl`/`ps1_swr`), and `PS1_INLINE_MEM` direct memory fast-paths.
- **COP2 GTE:** Full fixed-point Geometry Transformation Engine (`RTPS`, `RTPT`, `NCLIP`, `NCDS`, `DPCS`, `AVSZ3/4`, etc.) plus optional per-vertex `SZ`/`H` depth capture for 3D stereo rendering.
- **Overlay Lifter & Deduplicator (`tools/lift_overlays.py`):** Supports raw overlays and `PS-X EXE` overlays, pluggable entry discovery (`generic`, `mgs_chara`, `manifest`), multi-`load_addr` runtime switching (`ps1_overlay.c`), and cross-overlay identical function deduplication.
- **ISO/BIN Extractor (`tools/extract_psx_iso.py`):** Reads 2352-byte MODE2 `.bin` and 2048-byte `.iso` images, parses `SYSTEM.CNF` automatically, and supports `--extract-dir` and glob patterns.
- **Frustum Widener (`tools/patch_frustum.py`):** Generic GTE `RTPT`/`RTPS` frustum-culling widener for 5:3 Hor+ widescreen.

### PICA200 GPU & Stereoscopic 3D (`platform/3ds/src/pal_gfx.c`)
- **Ordering Table (OT) & Direct GP0/DMA2:** Walks PS1 Ordering Tables and translates polygons, lines, sprites, fills, and `MoveImage`/`LoadImage`/`StoreImage` VRAM operations to `citro3d`.
- **VRAM & CLUT Texture Cache:** Hash-indexed 4-bit, 8-bit, and 15-bit PS1 texture cache with palette/VRAM dirty tracking and ABR semi-transparency blending.
- **Framebuffer Post-FX Pool:** Ping-pong render targets for self-referencing VRAM/framebuffer effects, 16-bit & 24-bit VRAM blits, and vertical/horizontal double-buffering.
- **Display Modes & 800px 2D Mode:** Supports 5:3 Hor+ widescreen (`widescreen_hor_plus`), 5:3 stretched full-screen, or 4:3 pillarboxed (`PAL_ASPECT_PILLAR43`), plus an opt-in bottom-screen `DISPLAY` (`STRETCH` / `4:3`) toggle. Opt-in `enable_800px_2d` automatically switches the top screen to native `800×240` wide 2D mode whenever the 3D slider is off (on 3DS / New 3DS / New 2DS XL; guarded against Old 2DS) and seamlessly transitions back to `400×240` stereoscopic 3D when the slider is raised.
- **Hardware Stereoscopic 3D:** Opt-in `enable_stereo_3d` renders left and right eyes using GTE per-vertex `SZ` depth (with depth-cache fallback for 2D-in-3D elements) and `vshader.v.pica` stereo disparity, keeping 2D HUDs, menus, and FMVs locked at screen depth with zero CPU overhead when the 3D slider is off.

### Audio, MDEC & CD-ROM (`pal_audio.c`, `pal_mdec.c`, `ps1_mmio.c`)
- **24-Voice SPU + Reverb:** ADPCM decoding, hardware-accurate ADSR envelopes, SPU-IRQ double-buffered streaming, hardware reverb, and configurable master gain (`audio_gain_q8`, defaulting to `+0 dB`). Voice key-on/key-off follow real SPU same-cycle priority, so a `KON` issued in the same tick as a `KOFF` is not cut off (one-shot and cutscene voices survive).
- **CD-XA & Red Book CDDA:** Hardware-paced XA-ADPCM voice/music streaming (`CdlReadS`/`CdlReadN`, subheader EOF auto-pause, `CdlGetlocP`) and `.cue` TOC parsing for Red Book CDDA tracks (`CdlPlay`, `CdlGetTN`, `CdlGetTD`).
- **Multithreaded MDEC FMV:** Dual-core New 3DS AAN IDCT decoding with 16-bit and 24-bit RGB output and 2× CD-ROM STR pacing.

### PS1 BIOS, Storage, Input & Bottom-Screen UI
- **Cooperative Threading & Dynamic IRQs:** TCB/TCBH fiber task switching (`ChangeTh`, `OpenTh`, `CloseTh`) and automatic PsyQ IRQ callback table discovery via BIOS `B0:0x19` (`HookEntryInt`).
- **Controller Support:** Both `InitPAD`/`StartPAD` (`B0:0x12/13`) and `PAD_init`/`PAD_dr` (`B0:0x15/16`), analog C-Pad/C-Stick scaling, and opt-in P1/P2 port switching (`enable_port_toggle`).
- **Memory Cards & Multi-Disc:** Dual 128 KB `.mcr` memory cards on SDMC (`pal_memcard.c`) and 1–4 disc switching (`ps1_cd_swap_disc()`).
- **Modular Bottom-Screen UI (`pal_ui.c`):** Themeable 320×240 UI with 1–4 disc boot selector, `LOADING...` watchdog, `L+R` FPS readout, pluggable game font hooks, and `pal_ui_register_widget()` for game-specific touch buttons.

### Universal Runner, Split `.p2c` Payloads & Cryptographic OTA Updates (`platform/3ds/loader/`)
- **3-Way Legal Split (`BUILD_MODE=runner | payload | hooks`):**
  - **Universal Runner (`runner.cia` / `runner.3dsx`):** 100% open-source MIT runtime + 3DS PAL (178 MB `SystemModeExt` `.cia` + 124 MB `.3dsx`) with a Game Picker scanning `sdmc:/psx2ctr/<game_id>/`.
  - **User-Built Game Payload (`game.p2c`):** Built once on PC from the user's disc (`src/recomp/` + overlays + unmapped boot-only PS-X EXE tail streamed directly into RAM at boot), dynamically mapped RX via Luma3DS `MEMOP_MAP` with direct-`BL` import patching.
  - **Optional Game Hooks (`hooks.p2c`):** Tiny (~16 KB) 100% MIT game-specific hooks, `PalConfig`, and load-time function detours that override `game.p2c` without ever rebuilding the lifted payload.
  - **Runner ABI v1.2 (`get_3d_slider`):** Adds runner import index `39` (`pal_get_3d_slider`) so game hooks can read the physical stereoscopic 3D slider position for depth-aware rendering.
- **Cryptographic Over-the-Air (OTA) Updater (`pal_ota.c`, `tools/ota_sign.py`):**
  - On-demand `[Y]` / touch updater using `libcurl` + `mbedtls` (with embedded minimal root CA bundle) that tears down `socInit`/`acInit` before launching games.
  - Verifies **RFC 8032 Ed25519** signatures over release manifests (`manifest.json` + `manifest.sig`) and incremental **SHA-256** hashes over every downloaded binary before installing (`am:net` CIA self-update + APT relaunch, atomic `.3dsx` self-replace, or atomic `hooks.p2c` replace).

---

## Repository Layout

- **`tools/`** — Python & PowerShell pipeline:
  - `extract_psx_iso.py` — Extract `SYSTEM.CNF`, boot PS-X EXE, and files/directories (`--extract-dir`, globs) from `.bin`/`.iso` images.
  - `lift_ps1.py` — Static R3000A → C lifter for PS-X EXEs with automatic `.text` boundary detection.
  - `lift_overlays.py` — Static overlay lifter with native `PS-X EXE` header support, pluggable entry discovery (`generic` / `mgs_chara` / `manifest`), and deduplication.
  - `patch_frustum.py` — Generic GTE `RTPT`/`RTPS` frustum-culling widener for 5:3 Hor+ widescreen.
  - `p2c_pack.py` — Packs compiled split ELFs into `game.p2c` / `hooks.p2c` payloads for the Universal Runner.
  - `ota_sign.py` — Ed25519 keygen, manifest signing (`sign-runner` / `sign-hooks`), and SHA-256 verification.
  - `make_cia.py` — Packages a built `.elf` into a `.cia` (`bannertool` + `makerom`).
  - `test_citra.ps1` — Parameterized Citra smoke-test & `addr2line` diagnostic runner.
- **`runtime/`** — PS1 hardware/BIOS runtime (`ps1_cpu.h`, `ps1_gte.c`, `ps1_mem.c`, `ps1_mmio.c`, `ps1_bios.c`, `ps1_overlay.c`, `ps1_main.c`, `ps1_game_hooks.h`, `ps1_abi.h`, and `p2c/` module host/CRT).
- **`platform/3ds/`** — New 3DS PAL (`src/pal_gfx.c`, `pal_audio.c`, `pal_mdec.c`, `pal_memcard.c`, `pal_pad.c`, `pal_ui.c`, `pal_main.c`), Universal Runner & OTA (`loader/pal_loader.c`, `pal_game_picker.c`, `pal_ota.c`, `pal_ota_verify.c`, `pal_ed25519.c`), `shaders/vshader.v.pica`, `include/pal_config.h`, and reusable `core.mk`.
- **`template/`** — Starter `Makefile`, `game_hooks.c`, `game_config.json`, and `.gitignore` for bringing up a new PS1 title.
- **`tests/`** — Host verification suites (`test_ota.py`, `test_ota_c.c`).

---

## Requirements

- **devkitPro** (`devkitARM`, `libctru`, `citro3d`, `picasso`, `bin2s`, `3dsxtool`; `bannertool` + `makerom` for `.cia` builds).
- **Python 3.10+** (with `Pillow` if auto-generating icon/banner art in `make_cia.py`).
- **Citra** (optional, for automated smoke-testing with `tools/test_citra.ps1`).

---

## Quickstart for a New PS1 Game

Recommended sibling workspace layout (keeps copyrighted discs, extracted EXEs, lifted C, and build outputs out of git):
- `MyGame-PSX2CTR/` — Clean MIT-licensed N3DS port repo with `external/PSX2CTR` submodule.
- `MyGame-PSX2CTR-Testing/` — Local-only workspace (`discs/`, `assets/`, `src/recomp/`, `build-3ds/`), referenced via `TESTING_DIR ?= ../MyGame-PSX2CTR-Testing` in `Makefile`.

1. **Create a game project** (with `PSX2CTR` as a submodule at `external/PSX2CTR`) and copy `template/*` (including `template/.gitignore`) into the root of your game repo.
2. **Extract the PS-X EXE** from your disc image into `TESTING_DIR`:
   ```sh
   python external/PSX2CTR/tools/extract_psx_iso.py --bin ../MyGame-PSX2CTR-Testing/discs/game.bin --out ../MyGame-PSX2CTR-Testing/assets/disc1
   ```
3. **Lift the PS-X EXE to C** (`.text` bounds are auto-detected, or override via `game_config.json`):
   ```sh
   python external/PSX2CTR/tools/lift_ps1.py --config game_config.json --exe ../MyGame-PSX2CTR-Testing/assets/disc1/SLUS_000.00 --out ../MyGame-PSX2CTR-Testing/src/recomp
   ```
4. *(Optional)* **Lift overlays & widen GTE frustum checks**:
   ```sh
   python external/PSX2CTR/tools/lift_overlays.py --config game_config.json --overlays-dir ../MyGame-PSX2CTR-Testing/assets/disc1/overlays --out ../MyGame-PSX2CTR-Testing/src/recomp/overlays
   python external/PSX2CTR/tools/patch_frustum.py --config game_config.json --recomp-dir ../MyGame-PSX2CTR-Testing/src/recomp
   ```
5. **Build:**
   - **Monolithic `.3dsx`** (quick bring-up or Old 3DS standalone target):
     ```sh
     make -j8
     # Optional SD debug logging (automatically tracked across rebuilds):
     make -j8 DEBUG_LOG=1
     ```
   - **N3DS 3-Way Split / OTA** (`runner.cia`/`runner.3dsx` + `sdmc/psx2ctr/<game_id>/game.p2c` + `hooks.p2c`):
     ```sh
     make BUILD_MODE=runner -j8
     make BUILD_MODE=payload -j8
     make BUILD_MODE=hooks -j8
     ```
6. *(Optional)* **Smoke-test in Citra or package monolithic `.cia`**:
   ```powershell
   powershell -File external/PSX2CTR/tools/test_citra.ps1 -Config game_config.json -Seconds 8
   python external/PSX2CTR/tools/make_cia.py --config game_config.json --rsf platform/3ds/game.rsf
   ```

---

## Customization

- **`PalConfig` (`platform/3ds/include/pal_config.h`)**: Override weak `pal_get_config()` in `game_hooks.c` to configure `game_id`, `title_short`, SDMC disc/memcard paths, `disc_count` (`1..4`), `target_fps` (`30`/`60`), `enforce_fps_cap`, `audio_gain_q8` (`256` = `+0 dB`), `widescreen_hor_plus`, `default_aspect`, `enable_stereo_3d` (`stereo_depth_scale`, `stereo_convergence`), `enable_800px_2d` (native `800×240` wide 2D mode when the 3D slider is off; ignored on Old 2DS), opt-in bottom-screen toggles (`enable_port_toggle`, `enable_aspect_toggle`), `ui_theme`, and `PalGfxHeuristics`.
- **Weak Runtime Hooks (`runtime/ps1_game_hooks.h`)**: Implement only what your game needs (e.g. `ps1_game_hook_get_exe_for_disc` + `Ps1ExeDesc` for multi-EXE/multi-disc titles, `ps1_game_hook_on_boot`, `ps1_game_hook_on_vblank`, `ps1_game_hook_on_cd_nop`, custom UI font hooks `ps1_game_hook_ui_*`, or `ps1_game_hook_gpu_prim`). Standard PsyQ games automatically track their IRQ callback table via BIOS `B0:0x19` (`HookEntryInt`).
- **Multi-EXE Builds (`platform/3ds/core.mk`)**: Set `EXTRA_RECOMP_DIRS`, `EXTRA_OVL_DIRS`, and `EXTRA_EXE_SRCS` in your `Makefile` to link multiple lifted PS-X EXEs into one unified `.3dsx`.

---

## License

Licensed under the [MIT License](LICENSE).
