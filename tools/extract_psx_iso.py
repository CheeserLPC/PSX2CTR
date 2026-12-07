#!/usr/bin/env python3
"""Generic PS1 MODE2/2352 BIN or 2048-byte ISO-9660 extractor and PS-X EXE locator."""

import argparse
import fnmatch
import hashlib
import json
import re
import struct
import sys
from pathlib import Path

RAW_SECTOR_SIZE = 2352
RAW_USER_OFFSET = 24
ISO_SECTOR_SIZE = 2048
USER_DATA_SIZE = 2048


def detect_sector_layout(f) -> tuple[int, int]:
    """Detect whether disc image uses 2352-byte MODE2 raw sectors or 2048-byte ISO sectors."""
    f.seek(16 * RAW_SECTOR_SIZE + RAW_USER_OFFSET)
    raw_pvd = f.read(6)
    if len(raw_pvd) == 6 and raw_pvd[1:6] == b"CD001":
        return RAW_SECTOR_SIZE, RAW_USER_OFFSET

    f.seek(16 * ISO_SECTOR_SIZE)
    iso_pvd = f.read(6)
    if len(iso_pvd) == 6 and iso_pvd[1:6] == b"CD001":
        return ISO_SECTOR_SIZE, 0

    raise ValueError("Could not find ISO9660 PVD ('CD001') at LBA 16 in 2352-byte or 2048-byte layout")


def read_sector(f, lba: int, sector_size: int = RAW_SECTOR_SIZE, user_offset: int = RAW_USER_OFFSET) -> bytes:
    f.seek(lba * sector_size + user_offset)
    data = f.read(USER_DATA_SIZE)
    if len(data) != USER_DATA_SIZE:
        raise EOFError(f"Short read at LBA {lba}")
    return data


def read_extent(
    f,
    lba: int,
    size: int,
    sector_size: int = RAW_SECTOR_SIZE,
    user_offset: int = RAW_USER_OFFSET,
) -> bytes:
    chunks = []
    remaining = size
    cur_lba = lba
    while remaining > 0:
        sec = read_sector(f, cur_lba, sector_size=sector_size, user_offset=user_offset)
        take = min(remaining, USER_DATA_SIZE)
        chunks.append(sec[:take])
        remaining -= take
        cur_lba += 1
    return b"".join(chunks)


def parse_dir_entries(data: bytes) -> list[dict]:
    entries = []
    offset = 0
    while offset < len(data):
        rec_len = data[offset]
        if rec_len == 0:
            next_sec = ((offset // USER_DATA_SIZE) + 1) * USER_DATA_SIZE
            if next_sec >= len(data):
                break
            offset = next_sec
            continue
        rec = data[offset : offset + rec_len]
        lba = struct.unpack_from("<I", rec, 2)[0]
        size = struct.unpack_from("<I", rec, 10)[0]
        flags = rec[25]
        name_len = rec[32]
        raw_name = rec[33 : 33 + name_len]
        if raw_name == b"\x00":
            name = "."
        elif raw_name == b"\x01":
            name = ".."
        else:
            name = raw_name.decode("ascii", errors="replace").split(";")[0]
        entries.append(
            {
                "name": name,
                "lba": lba,
                "size": size,
                "is_dir": bool(flags & 0x02),
                "flags": flags,
            }
        )
        offset += rec_len
    return entries


def find_disc_image(disc_dir: Path) -> Path:
    for ext in ("*.bin", "*.iso", "*.img"):
        matches = sorted(disc_dir.glob(ext))
        if matches:
            return matches[0]
    raise FileNotFoundError(f"No .bin/.iso/.img file found in {disc_dir}")


def walk_iso_tree(
    f,
    lba: int,
    size: int,
    prefix: str = "",
    sector_size: int = RAW_SECTOR_SIZE,
    user_offset: int = RAW_USER_OFFSET,
) -> list[dict]:
    data = read_extent(f, lba, size, sector_size=sector_size, user_offset=user_offset)
    entries = parse_dir_entries(data)
    all_entries = []
    for e in entries:
        if e["name"] in (".", ".."):
            continue
        rel_path = f"{prefix}/{e['name']}" if prefix else e["name"]
        entry = {**e, "path": rel_path}
        all_entries.append(entry)
        if e["is_dir"]:
            all_entries.extend(
                walk_iso_tree(
                    f,
                    e["lba"],
                    e["size"],
                    rel_path,
                    sector_size=sector_size,
                    user_offset=user_offset,
                )
            )
    return all_entries


def parse_system_cnf(text: str) -> str | None:
    """Extract boot EXE ISO path from SYSTEM.CNF (e.g. 'BOOT = cdrom:\\SLUS_000.00;1')."""
    m = re.search(r"BOOT\s*=\s*cdrom:\s*([^\r\n;]+)", text, flags=re.IGNORECASE)
    if not m:
        return None
    rel = m.group(1).strip().replace("\\", "/").lstrip("/")
    return rel


def find_iso_entry(entries: list[dict], target: str) -> dict | None:
    norm = target.strip().replace("\\", "/").lstrip("/").upper()
    match = next((e for e in entries if not e["is_dir"] and e["path"].upper() == norm), None)
    if match is None:
        base = Path(norm).name.upper()
        match = next((e for e in entries if not e["is_dir"] and e["name"].upper() == base), None)
    return match


def main() -> int:
    parser = argparse.ArgumentParser(description="Extract PS-X EXE, SYSTEM.CNF, and files from a PS1 BIN/ISO.")
    parser.add_argument("--bin", "--iso", dest="image", type=Path, default=None, help="Path to .bin or .iso disc image")
    parser.add_argument("--disc-dir", type=Path, default=Path("discs/disc1"), help="Directory to search if --bin/--iso omitted")
    parser.add_argument("--out", type=Path, default=Path("assets/disc1"), help="Output directory")
    parser.add_argument("--config", type=Path, default=None, help="Optional game_config.json path")
    parser.add_argument("--exe", type=str, default=None, help="Override boot EXE filename/path to extract")
    parser.add_argument("--extract", action="append", default=[], help="Additional ISO file path/name or glob (e.g. 'PSX/PROG2/*.EXE') to extract (repeatable)")
    parser.add_argument("--extract-dir", action="append", default=[], help="Extract all files in an ISO directory, optionally ':subdir' (e.g. 'PSX/PROG2:overlays')")
    parser.add_argument("--verify-sha256", type=str, default=None, help="Optional expected SHA-256 of extracted boot EXE")
    parser.add_argument("--list", action="store_true", help="List ISO-9660 directory tree and exit")
    args = parser.parse_args()

    cfg: dict = {}
    if args.config is not None:
        cfg = json.loads(args.config.read_text(encoding="utf-8"))

    image_path = args.image if args.image else find_disc_image(args.disc_dir)

    with open(image_path, "rb") as f:
        sector_size, user_offset = detect_sector_layout(f)
        pvd = read_sector(f, 16, sector_size=sector_size, user_offset=user_offset)
        volume_id = pvd[40:72].decode("ascii", errors="replace").strip()
        root_rec = pvd[156:190]
        root_lba = struct.unpack_from("<I", root_rec, 2)[0]
        root_size = struct.unpack_from("<I", root_rec, 10)[0]

        entries = walk_iso_tree(f, root_lba, root_size, sector_size=sector_size, user_offset=user_offset)

        print(f"Image: {image_path} ({sector_size} bytes/sector, data_offset={user_offset})")
        print(f"Volume ID: {volume_id}")
        print(f"ISO9660 directory tree ({len(entries)} entries):")
        for e in entries:
            kind = "<DIR>" if e["is_dir"] else "FILE "
            print(f"  {kind} {e['path']:36s} LBA={e['lba']:6d}  size={e['size']:10d}")

        if args.list:
            return 0

        out_dir: Path = args.out
        out_dir.mkdir(parents=True, exist_ok=True)
        extracted: dict[str, dict] = {}

        boot_exe: str | None = args.exe
        sys_cnf_entry = find_iso_entry(entries, "SYSTEM.CNF")
        if sys_cnf_entry is not None:
            sys_blob = read_extent(
                f,
                sys_cnf_entry["lba"],
                sys_cnf_entry["size"],
                sector_size=sector_size,
                user_offset=user_offset,
            )
            (out_dir / sys_cnf_entry["name"]).write_bytes(sys_blob)
            sys_sha = hashlib.sha256(sys_blob).hexdigest()
            extracted[sys_cnf_entry["name"]] = {
                "path": sys_cnf_entry["path"],
                "size": len(sys_blob),
                "sha256": sys_sha,
                "lba": sys_cnf_entry["lba"],
            }
            print(f"Extracted {out_dir / sys_cnf_entry['name']} ({len(sys_blob)} bytes, SHA-256={sys_sha})")
            if boot_exe is None:
                boot_exe = parse_system_cnf(sys_blob.decode("ascii", errors="replace"))

        if boot_exe is None and cfg.get("exe_name"):
            boot_exe = cfg["exe_name"]

        targets: list[tuple[str, Path]] = []
        if boot_exe:
            targets.append((boot_exe, out_dir))
        for extra in args.extract:
            norm_pat = extra.replace("\\", "/").lstrip("/").upper()
            if any(ch in norm_pat for ch in ("*", "?", "[")):
                matched = [
                    e for e in entries
                    if not e["is_dir"] and (
                        fnmatch.fnmatch(e["path"].upper(), norm_pat)
                        or fnmatch.fnmatch(e["name"].upper(), norm_pat)
                    )
                ]
                if not matched:
                    print(f"WARNING: glob {extra} matched no files on disc", file=sys.stderr)
                for m in matched:
                    targets.append((m["path"], out_dir))
            else:
                targets.append((extra, out_dir))
        for dir_spec in args.extract_dir:
            if ":" in dir_spec:
                iso_dir, sub = dir_spec.split(":", 1)
                dest_dir = out_dir / sub
            else:
                iso_dir = dir_spec
                dest_dir = out_dir
            prefix = iso_dir.replace("\\", "/").strip("/").upper() + "/"
            matched = [
                e for e in entries
                if not e["is_dir"] and e["path"].upper().startswith(prefix)
                and "/" not in e["path"][len(prefix):]
            ]
            if not matched:
                print(f"WARNING: directory {iso_dir} matched no files on disc", file=sys.stderr)
            for m in matched:
                targets.append((m["path"], dest_dir))

        boot_sha256: str | None = None
        seen_dests: set[Path] = set()
        for target, dest_dir in targets:
            match = find_iso_entry(entries, target)
            if match is None:
                print(f"WARNING: {target} not found on disc", file=sys.stderr)
                continue
            dest_dir.mkdir(parents=True, exist_ok=True)
            dest = dest_dir / match["name"]
            if dest in seen_dests:
                continue
            seen_dests.add(dest)
            blob = read_extent(
                f,
                match["lba"],
                match["size"],
                sector_size=sector_size,
                user_offset=user_offset,
            )
            dest.write_bytes(blob)
            sha256 = hashlib.sha256(blob).hexdigest()
            extracted[match["name"]] = {
                "path": match["path"],
                "size": len(blob),
                "sha256": sha256,
                "lba": match["lba"],
            }
            if boot_exe and match["name"].upper() == Path(boot_exe).name.upper():
                boot_sha256 = sha256
            print(f"Extracted {dest} ({len(blob)} bytes, SHA-256={sha256})")

    meta = {
        "image_file": str(image_path),
        "sector_size": sector_size,
        "volume_id": volume_id,
        "boot_exe": boot_exe,
        "root_lba": root_lba,
        "root_size": root_size,
        "entries": entries,
        "extracted": extracted,
    }
    (out_dir / "disc_info.json").write_text(json.dumps(meta, indent=2) + "\n", encoding="utf-8")

    if boot_exe and boot_sha256 is None:
        print(f"ERROR: Boot executable '{boot_exe}' was not extracted!", file=sys.stderr)
        return 1

    if args.verify_sha256:
        expected = args.verify_sha256.strip().lower()
        if boot_sha256 != expected:
            print(
                f"ERROR: Boot EXE SHA-256 mismatch!\n"
                f"  got:      {boot_sha256}\n"
                f"  expected: {expected}",
                file=sys.stderr,
            )
            return 1
        print("SHA-256 verification PASSED.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
