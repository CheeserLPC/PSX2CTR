# PSX2CTR — PlayStation 1 → New 3DS Static Recompilation SDK & Universal Runner (`v__VERSION__`)

This release updates the **Universal Runner** (`runner.cia` / `runner.3dsx`) with **ABI v1.2**, adding hardware stereoscopic 3D slider access for game hooks, together with the SPU cutscene-audio fix.

> **Note:** No copyrighted game assets, disc images, or lifted game code are included in this release. The **Universal Runner** (`runner.cia` / `runner.3dsx`) and SDK are 100% open-source MIT software. To play a supported game, build its `game.p2c` payload once on PC from your own legally obtained disc dump using that game's PSX2CTR repository (such as [Spyro-PSX2CTR-N3DS](https://github.com/CheeserLPC/Spyro-PSX2CTR-N3DS)).

---

## What's Included in This Release

- **`runner.cia` *(Recommended — 178 MB Mode + In-App Self-Update)*:** Install via FBI on a **New Nintendo 3DS / New 2DS XL** running **Luma3DS**. Grants 178 MB extended application memory (`SystemModeExt`) and supports in-app OTA self-updating via `am:net` + automatic relaunch.
- **`runner.3dsx` *(Homebrew Launcher — 124 MB Mode)*:** Copy to `sdmc:/3ds/PSX2CTR.3dsx` to launch via Homebrew Launcher. Supports atomic in-place `.3dsx` OTA self-updating.
- **`manifest.json` & `manifest.sig`:** Cryptographically signed (**RFC 8032 Ed25519** + **SHA-256**) OTA release metadata (ABI v1.2) used automatically by the Runner's built-in updater.
- **`runner_cia_qr.png`:** QR code for one-shot FBI remote install over Wi-Fi.

---

## Highlights

- **800px Wide 2D Mode (`enable_800px_2d`):** Automatically switches the top screen to native `800×240` high-resolution 2D mode whenever the 3D slider is off (on 3DS / New 3DS / New 2DS XL; guarded against Old 2DS), and seamlessly switches back to `400×240` Stereoscopic 3D when the slider is raised.
- **SPU Non-Looping-Only KON Latch Fix:** Limits the same-cycle KON-over-KOFF latch to non-looping voices, fixing the stuck boot tone while preserving cutscene narration/voice.
- **ABI v1.2 — Hardware Stereoscopic 3D Slider:** Appended `pal_get_3d_slider` (import index `39`) to `Ps1RunnerApi`, so per-game `hooks.p2c` modules can read the physical 3D slider position and render depth-aware stereoscopic views. Backwards-compatible with ABI v1.0 / v1.1 `game.p2c` payloads.
- **Stereoscopic 3D rendering support:** Right-eye presentation pass and GTE depth-cache fallback so 3D scenes render correctly in stereo, including 2D-in-3D elements.
- **SPU KON/KOFF same-cycle priority fix:** Key-on now correctly wins over key-off when both occur in the same SPU register write, so cutscene narration/voice (voice 0) is no longer silenced.
- **Retained:** Universal Runner 3-way legal split (`game.p2c` + `hooks.p2c`), cryptographically signed OTA updates, PICA200 renderer with Hor+ widescreen, 44.1 kHz `ndsp` audio with reverb, MDEC FMV, DualShock and dual Memory Cards.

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
