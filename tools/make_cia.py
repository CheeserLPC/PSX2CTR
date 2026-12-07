#!/usr/bin/env python3
"""Package a compiled New 3DS .elf into a .cia using bannertool and makerom."""

import argparse
import json
import os
import shutil
import subprocess
import sys
import wave
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path.cwd()


def find_tool(name: str, env_var: str) -> Path:
    env_path = os.environ.get(env_var)
    if env_path:
        p = Path(env_path)
        if p.exists():
            return p

    found = shutil.which(name)
    if found:
        return Path(found)

    devkitpro = os.environ.get("DEVKITPRO")
    if devkitpro:
        for ext in (".exe", ""):
            candidate = Path(devkitpro) / "tools" / "bin" / f"{name}{ext}"
            if candidate.exists():
                return candidate

    raise FileNotFoundError(
        f"Could not find {name}. Add it to PATH or set {env_var}=/path/to/{name}."
    )


def generate_placeholder_icon(out_png: Path, label: str) -> Path:
    im = Image.new("RGBA", (48, 48), (10, 14, 20, 255))
    d = ImageDraw.Draw(im)
    d.rectangle([2, 2, 45, 45], outline=(90, 195, 245, 255), width=2)
    d.line([(24, 6), (24, 41)], fill=(34, 72, 104, 255), width=1)
    d.line([(6, 24), (41, 24)], fill=(34, 72, 104, 255), width=1)
    d.text((8, 18), label[:6].upper(), fill=(230, 245, 255, 255))
    im.save(out_png)
    return out_png


def generate_placeholder_banner(out_png: Path, title: str, subtitle: str) -> Path:
    b = Image.new("RGBA", (256, 128), (10, 14, 20, 255))
    bd = ImageDraw.Draw(b)
    bd.rectangle([6, 6, 249, 121], outline=(90, 195, 245, 255), width=2)
    bd.line([(128, 12), (128, 115)], fill=(34, 72, 104, 255), width=1)
    bd.line([(14, 64), (241, 64)], fill=(34, 72, 104, 255), width=1)
    bd.text((24, 46), title[:28], fill=(230, 245, 255, 255))
    bd.text((24, 72), subtitle[:32], fill=(120, 185, 225, 255))
    b.save(out_png)
    return out_png


def generate_silent_wav(out_wav: Path) -> Path:
    with wave.open(str(out_wav), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(32730)
        w.writeframes(bytes(4 * (32730 // 2)))
    return out_wav


def main() -> int:
    parser = argparse.ArgumentParser(description="Package a 3DS ELF into a CIA via bannertool + makerom.")
    parser.add_argument("--config", type=Path, default=None, help="Optional game_config.json path")
    parser.add_argument("--elf", type=Path, default=None, help="Input .elf path")
    parser.add_argument("--rsf", type=Path, default=None, help="Input .rsf path")
    parser.add_argument("--out", type=Path, default=None, help="Output .cia path")
    parser.add_argument("--art-dir", type=Path, default=None, help="Scratch directory for icon/banner build files")
    parser.add_argument("--short-title", type=str, default=None, help="SMDH short title")
    parser.add_argument("--long-title", type=str, default=None, help="SMDH long title")
    parser.add_argument("--publisher", type=str, default=None, help="SMDH publisher")
    parser.add_argument("--icon-label", type=str, default=None, help="Short label on auto-generated 48x48 icon")
    parser.add_argument("--icon", type=Path, default=None, help="Custom 48x48 icon PNG")
    parser.add_argument("--banner", type=Path, default=None, help="Custom 256x128 banner PNG")
    parser.add_argument("--banner-wav", type=Path, default=None, help="Custom banner audio WAV")
    args = parser.parse_args()

    cfg: dict = {}
    if args.config is not None:
        cfg = json.loads(args.config.read_text(encoding="utf-8"))
    cia_cfg = cfg.get("cia", {}) if isinstance(cfg.get("cia"), dict) else {}

    game_id = cfg.get("game_id", "ps1_game")
    title = cfg.get("title", "PS1 Recompilation")

    elf_path = args.elf or Path(cia_cfg.get("elf", f"build-3ds/{game_id}.elf"))
    rsf_path = args.rsf or Path(cia_cfg.get("rsf", f"platform/3ds/{game_id}.rsf"))
    out_cia = args.out or Path(cia_cfg.get("out", f"build-3ds/{game_id}.cia"))
    art_dir = args.art_dir or (out_cia.parent / "cia_art")

    short_title = args.short_title or cia_cfg.get("short_title") or title
    long_title = args.long_title or cia_cfg.get("long_title") or f"{title} (New 3DS)"
    publisher = args.publisher or cia_cfg.get("publisher") or "PSX2CTR"
    icon_label = args.icon_label or cia_cfg.get("icon_label") or game_id[:6]

    if not elf_path.exists():
        print(f"Missing {elf_path}; build the 3DS ELF first.", file=sys.stderr)
        return 1
    if not rsf_path.exists():
        print(f"Missing {rsf_path}; provide an RSF file with --rsf.", file=sys.stderr)
        return 1

    bannertool = find_tool("bannertool", "BANNERTOOL")
    makerom = find_tool("makerom", "MAKEROM")

    art_dir.mkdir(parents=True, exist_ok=True)
    icon_png = args.icon or (
        Path(cia_cfg["icon"]) if cia_cfg.get("icon") else generate_placeholder_icon(art_dir / "icon.png", icon_label)
    )
    banner_png = args.banner or (
        Path(cia_cfg["banner"]) if cia_cfg.get("banner") else generate_placeholder_banner(art_dir / "banner.png", title, "PS1 -> New 3DS Recomp")
    )
    banner_wav = args.banner_wav
    if banner_wav is None:
        if cia_cfg.get("banner_wav"):
            banner_wav = Path(cia_cfg["banner_wav"])
        elif (ROOT / "banner.wav").exists():
            banner_wav = ROOT / "banner.wav"
        else:
            banner_wav = generate_silent_wav(art_dir / "banner.wav")

    icon_icn = art_dir / "icon.icn"
    banner_bnr = art_dir / "banner.bnr"

    subprocess.run(
        [str(bannertool), "makebanner", "-i", str(banner_png), "-a", str(banner_wav), "-o", str(banner_bnr)],
        check=True,
    )
    subprocess.run(
        [
            str(bannertool),
            "makesmdh",
            "-s",
            short_title,
            "-l",
            long_title,
            "-p",
            publisher,
            "-i",
            str(icon_png),
            "-o",
            str(icon_icn),
        ],
        check=True,
    )

    out_cia.parent.mkdir(parents=True, exist_ok=True)
    tmp_cia = out_cia.with_suffix(".cia.tmp")
    subprocess.run(
        [
            str(makerom),
            "-f",
            "cia",
            "-o",
            str(tmp_cia),
            "-elf",
            str(elf_path),
            "-rsf",
            str(rsf_path),
            "-icon",
            str(icon_icn),
            "-banner",
            str(banner_bnr),
        ],
        check=True,
    )
    tmp_cia.replace(out_cia)
    print(f"Created {out_cia} ({out_cia.stat().st_size} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
