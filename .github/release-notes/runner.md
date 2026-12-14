# PSX2CTR — PlayStation 1 → New 3DS Static Recompilation SDK & Universal Runner (`v__VERSION__`)

This release updates the **Universal Runner** (`runner.cia` / `runner.3dsx`, **ABI v1.2**) with major **CD-ROM pacing & `INT2` timing fixes**, **3D stereoscopic rendering performance & state-resync fixes**, **SPU `KOFF` race & texture eviction fixes**, and **Crash Bandicoot (`crash`) OTA hooks repo support**.

> **Note:** No copyrighted game assets, disc images, or lifted game code are included in this release. The **Universal Runner** (`runner.cia` / `runner.3dsx`) and SDK are 100% open-source MIT software. To play a supported game, build its `game.p2c` payload once on PC from your own legally obtained disc dump using that game's PSX2CTR repository (such as [Crash-PSX2CTR-N3DS](https://github.com/CheeserLPC/Crash-PSX2CTR-N3DS) or [Spyro-PSX2CTR-N3DS](https://github.com/CheeserLPC/Spyro-PSX2CTR-N3DS)).

---

## What's Included in This Release

- **`runner.cia` *(Recommended — 178 MB Mode + In-App Self-Update)*:** Install via FBI on a **New Nintendo 3DS / New 2DS XL** running **Luma3DS**. Grants 178 MB extended application memory (`SystemModeExt`) and supports in-app OTA self-updating via `am:net` + automatic relaunch.
- **`runner.3dsx` *(Homebrew Launcher — 124 MB Mode)*:** Copy to `sdmc:/3ds/PSX2CTR.3dsx` to launch via Homebrew Launcher. Supports atomic in-place `.3dsx` OTA self-updating.
- **`manifest.json` & `manifest.sig`:** Cryptographically signed (**RFC 8032 Ed25519** + **SHA-256**) OTA release metadata (ABI v1.2) used automatically by the Runner's built-in updater.
- **`runner_cia_qr.png`:** QR code for one-shot FBI remote install over Wi-Fi.

---

## Highlights (`v0.1.2-beta` → `v__VERSION__`)

- **CD-ROM Sector Pacing & `INT2` Delivery Fixes (`ps1_mmio.c`, `ps1_mem.c`):**
  - Paced `CdlReadN` / `CdlReadS` data sectors to authentic 1x/2x cadence (`<= 2` sectors per VBlank) and delivered CD `INT2` cleanly after `INT3` acknowledgement, fixing level-exit and streaming hangs.
  - Added `r8`/`r16` I/O poll pumps for games polling `0x1F801800` / `0x1F801070`, simplified the 3DS chunk reader to a single-threaded unbuffered path, and tightened APT polling.
- **Stereoscopic 3D Performance & State-Resync (`pal_gfx.c`, `ps1_gte.c`):**
  - Replays the right-eye PICA200 command buffer directly via `GPUCMD_AddRawCommands` with a cmdbuf headroom guard and citro3d shadow-state resync, eliminating 3D splash/vertical-line artifacts and boosting stereo 3D framerate.
  - Optimized the 3D stereo Ordering Table path (inv-Z LUT, skipped fallback depth writes, inline scissor) and shrank the GTE depth cache.
- **Rendering & Transition Fixes (`pal_gfx.c`):**
  - Always clears `sTopTarget` on direct-draw frames to prevent stale polygons during screen transitions.
  - Inset textured rectangle right/bottom UVs by `0.01` texel to prevent texture-atlas edge bleed.
  - Fixed texture-cache eviction counter tracking to prevent premature VRAM texture eviction.
- **SPU Audio (`pal_audio.c`):**
  - Fixed SPU `KOFF` race condition that caused short sound effects to truncate prematurely.
- **OTA Updater (`pal_ota.c`):**
  - Added built-in default OTA repository fallback for `crash` (`CheeserLPC/Crash-PSX2CTR-N3DS`) alongside `spyro`.
- **Retained:** Universal Runner 3-way legal split (`game.p2c` + `hooks.p2c`), `800×240` wide 2D mode (`enable_800px_2d`), ABI v1.2 hardware 3D slider (`pal_get_3d_slider`), Hor+ widescreen, 44.1 kHz `ndsp` audio with reverb, MDEC FMV, DualShock, and dual Memory Cards.

---

## Install `runner.cia` via FBI (QR Code)

Open **FBI** on your New 3DS -> **Remote Install** -> **Scan QR Code** and scan below to download and install `runner.cia` directly:

![FBI QR Code for runner.cia](__BASE_URL__/runner_cia_qr.png)

---

## 3DS SD Card Setup

1. Install **`runner.cia`** via FBI *(or copy **`runner.3dsx`** to `sdmc:/3ds/PSX2CTR.3dsx`)*.
2. Place each game's files on your SD card under `sdmc:/psx2ctr/<game_id>/`:

```text
sdmc:/psx2ctr/<game_id>/game.p2c    <- user-built once on PC from your disc
sdmc:/psx2ctr/<game_id>/hooks.p2c   <- open-source hooks (built locally or fetched via OTA)
sdmc:/psx2ctr/<game_id>/disc1.bin   <- your legally dumped PS1 MODE2/2352 .bin
```

Launch **PSX2CTR** on a **New Nintendo 3DS / New 3DS XL / New 2DS XL** (with **Luma3DS**) and enjoy!
