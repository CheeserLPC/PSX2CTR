#!/usr/bin/env python3
"""Generic 5:3 Hor+ frustum-culling widener for lifted PS1 GTE (RTPT/RTPS) functions."""

import argparse
import json
import re
from pathlib import Path

GTE_MARKERS = (
    "ps1_gte_exec(cpu, 0x4A280030u);",  # RTPT
    "ps1_gte_exec(cpu, 0x4A180001u);",  # RTPS
)

BOUND_RE = re.compile(
    r"\(int32_t\)cpu->r\[(\d+)\]\s*<\s*(\(-(?:160|200|112|120)\)|(?:161|201|113|121))\b"
)


def widen_segment(seg: str, x_bound: int, y_bound: int, allowed_regs: set[str] | None) -> tuple[str, int]:
    """Widen signed 320x224/240 frustum bounds inside a single function segment."""
    count = 0
    x_neg_vals = {"(-160)", "(-200)"}
    x_pos_vals = {"161", "201"}
    y_neg_vals = {"(-112)", "(-120)"}
    y_pos_vals = {"113", "121"}

    def _sub(m: re.Match) -> str:
        nonlocal count
        reg, val = m.group(1), m.group(2)
        if allowed_regs is not None and reg not in allowed_regs:
            return m.group(0)
        if val in x_neg_vals:
            new_val = f"(-{x_bound})"
        elif val in x_pos_vals:
            new_val = str(x_bound + 1)
        elif val in y_neg_vals:
            new_val = f"(-{y_bound})"
        elif val in y_pos_vals:
            new_val = str(y_bound + 1)
        else:
            return m.group(0)
        count += 1
        return f"(int32_t)cpu->r[{reg}] < {new_val}"

    new_seg = BOUND_RE.sub(_sub, seg)
    return new_seg, count


def patch_file(
    path: Path,
    x_bound: int,
    y_bound: int,
    allowed_regs: set[str] | None,
    all_funcs: bool,
    dry_run: bool,
) -> int:
    text = path.read_text(encoding="utf-8")
    if all_funcs:
        new_text, hits = widen_segment(text, x_bound, y_bound, allowed_regs)
        if hits and not dry_run:
            path.write_text(new_text, encoding="utf-8")
        return hits

    total_hits = 0
    idx = 0
    while True:
        positions = [text.find(m, idx) for m in GTE_MARKERS]
        positions = [p for p in positions if p >= 0]
        if not positions:
            break
        pos = min(positions)
        end = text.find("\n}\n", pos)
        if end < 0:
            end = len(text)
        seg = text[pos:end]
        new_seg, hits = widen_segment(seg, x_bound, y_bound, allowed_regs)
        if hits:
            text = text[:pos] + new_seg + text[end:]
            total_hits += hits
            idx = pos + len(new_seg)
        else:
            idx = end

    if total_hits and not dry_run:
        path.write_text(text, encoding="utf-8")
    return total_hits


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Widen GTE RTPT/RTPS 4:3 screen-space culling bounds for 5:3 Hor+ widescreen."
    )
    parser.add_argument("--recomp-dir", type=Path, default=Path("src/recomp"), help="Lifted recomp directory")
    parser.add_argument("--overlays-dir", type=Path, default=None, help="Optional lifted overlays directory (default: <recomp-dir>/overlays if present)")
    parser.add_argument("--config", type=Path, default=None, help="Optional game_config.json path")
    parser.add_argument("--x-bound", type=int, default=320, help="New symmetric X half-width bound (default: 320 -> [-320..320])")
    parser.add_argument("--y-bound", type=int, default=220, help="New symmetric Y half-height bound (default: 220 -> [-220..220])")
    parser.add_argument("--regs", type=str, default=None, help="Optional comma-separated register numbers to widen (e.g. 2,3)")
    parser.add_argument("--all-funcs", action="store_true", help="Scan all functions rather than only RTPT/RTPS functions")
    parser.add_argument("--dry-run", action="store_true", help="Report matches without modifying files")
    args = parser.parse_args()

    if args.config is not None:
        cfg = json.loads(args.config.read_text(encoding="utf-8"))
        ws = cfg.get("widescreen", {})
        if ws and not ws.get("frustum_widen", True):
            print("Skipping frustum widening (widescreen.frustum_widen is false in config).")
            return 0

    allowed_regs = None
    if args.regs:
        allowed_regs = {tok.strip() for tok in args.regs.split(",") if tok.strip()}

    dirs = [args.recomp_dir]
    ovl_dir = args.overlays_dir if args.overlays_dir is not None else (args.recomp_dir / "overlays")
    if ovl_dir.is_dir() and ovl_dir not in dirs:
        dirs.append(ovl_dir)

    patched_files = 0
    total_hits = 0
    for d in dirs:
        if not d.is_dir():
            continue
        for c_path in sorted(d.glob("*.c")):
            hits = patch_file(c_path, args.x_bound, args.y_bound, allowed_regs, args.all_funcs, args.dry_run)
            if hits:
                patched_files += 1
                total_hits += hits
                mode = "would widen" if args.dry_run else "widened"
                print(f"  {c_path}: {mode} {hits} bound check(s)")

    print(f"Frustum patch summary: {total_hits} check(s) across {patched_files} file(s).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
