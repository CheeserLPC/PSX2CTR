#!/usr/bin/env python3
"""Lift PS1 stage/module overlay binaries to C using tools/lift_ps1.py."""

import argparse
import json
import re
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from lift_ps1 import (
    MipsLifter,
    decode_fields,
    is_branch_or_jump,
    load_extra_funcs,
    parse_addr,
    s16,
)

DEFAULT_OVERLAY_LOAD_ADDR = 0x800C0000


def is_valid_mips_insn(w: int) -> bool:
    """Return True if 32-bit word w is a supported MIPS R3000A instruction."""
    op, rs, rt, rd, sa, fn, imm, _ = decode_fields(w)
    if op == 0:
        return fn in (
            0, 2, 3, 4, 6, 7, 8, 9, 12, 13,
            16, 17, 18, 19, 24, 25, 26, 27,
            32, 33, 34, 35, 36, 37, 38, 39, 42, 43,
        )
    if op in (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15):
        if op == 1 and rt not in (0, 1, 16, 17):
            return False
        return True
    if op == 0x10:
        return rs in (0, 4) or (rs >= 16 and fn == 0x10)
    if op == 0x12:
        return rs in (0, 2, 4, 6) or rs >= 16
    if op in (32, 33, 34, 35, 36, 37, 38, 40, 41, 42, 43, 46, 50, 58):
        return True
    return False


class OverlayLifter(MipsLifter):
    """Subclass of MipsLifter for raw overlay binaries loaded at a fixed RAM address."""

    def __init__(
        self,
        ovl_bytes: bytes,
        load_addr: int = DEFAULT_OVERLAY_LOAD_ADDR,
        entry_mode: str = "generic",
        extra_funcs: list[int] | set[int] | None = None,
        text_start: int | None = None,
        text_end: int | None = None,
    ):
        self.prefix = ""
        rem = len(ovl_bytes) & 3
        if rem:
            ovl_bytes = ovl_bytes + b"\x00" * (4 - rem)
        self.exe = ovl_bytes
        self.entry_pc = load_addr
        self.init_gp = 0
        self.t_addr = load_addr
        self.t_size = len(ovl_bytes)
        self.d_addr = 0
        self.d_size = 0
        self.b_addr = 0
        self.b_size = 0
        self.sp_base = 0
        self.sp_off = 0
        self.image = ovl_bytes
        self.img_end = load_addr + len(ovl_bytes)
        self.entry_mode = entry_mode
        self.override_text_start = text_start
        self.override_text_end = text_end
        self.extra_funcs = {
            a for a in (extra_funcs or ()) if self.t_addr <= a < self.img_end and (a & 3) == 0
        }
        self.warnings = []
        self.unsupported = []
        self.total_insns = 0

    def _discover_seed_entries(self) -> tuple[set[int], int]:
        """Return (seed_funcs, min_code_start) according to self.entry_mode."""
        if self.entry_mode == "mgs_chara":
            # Parse MGS1 CHARA _StageCharacterEntries[] { class_id, func_ptr } at offset 0 until {0, 0}
            off = 0
            chara_funcs: set[int] = set(self.extra_funcs)
            while off + 8 <= len(self.image):
                cid, func = struct.unpack_from("<II", self.image, off)
                if cid == 0 and func == 0:
                    off += 8
                    break
                if self.t_addr <= func < self.img_end and (func & 3) == 0:
                    chara_funcs.add(func)
                off += 8
            return chara_funcs, self.t_addr + off

        if self.entry_mode == "manifest":
            return set(self.extra_funcs), self.t_addr

        # generic mode: use extra_funcs if any, start scanning from t_addr
        return set(self.extra_funcs), self.t_addr

    def discover_overlay_functions(self) -> tuple[list[tuple[int, int]], set[int], int, int]:
        """Discover (start, end) function ranges, data_ptrs, text_start, text_end."""
        seed_funcs, min_code_start = self._discover_seed_entries()

        # 1. Find text_start
        if self.override_text_start is not None:
            text_start = max(self.t_addr, min(self.override_text_start, self.img_end))
        elif self.entry_mode == "manifest" and seed_funcs:
            text_start = min(seed_funcs)
        else:
            first_prologue = self.img_end
            for addr in range(min_code_start, self.img_end, 4):
                w = self.rd32(addr)
                if (w & 0xFFFF8000) == 0x27BD8000:
                    first_prologue = addr
                    break
            candidates = [first_prologue] + [f for f in seed_funcs if f >= min_code_start]
            text_start = min(candidates)
            if text_start >= self.img_end:
                text_start = min_code_start

        # 2. Find text_end: scan forward from text_start, tracking last jr $ra + delay slot.
        if self.override_text_end is not None:
            text_end = max(text_start, min(self.override_text_end, self.img_end))
        else:
            last_jr_end = text_start
            for addr in range(text_start, self.img_end, 4):
                w = self.rd32(addr)
                if not is_valid_mips_insn(w) and addr >= last_jr_end:
                    break
                if w == 0x03E00008 and addr + 8 <= self.img_end:
                    end = addr + 8
                    while end < self.img_end and self.rd32(end) == 0:
                        end += 4
                    last_jr_end = end
            for sf in seed_funcs:
                if last_jr_end <= sf < self.img_end:
                    a = sf
                    while a + 4 <= self.img_end and is_valid_mips_insn(self.rd32(a)):
                        w = self.rd32(a)
                        a += 4
                        if w == 0x03E00008 or (w >> 26) == 2 or (w & 0xFC1FFFFF) == 8:
                            if a + 4 <= self.img_end:
                                a += 4  # delay slot
                            break
                    if a > last_jr_end:
                        last_jr_end = a
            text_end = min(self.img_end, last_jr_end)
            if text_end <= text_start:
                text_end = self.img_end

        # 3. Collect data_ptrs from .data (before text_start) and .rdata/.sdata (after text_end)
        data_ptrs: set[int] = set()
        for addr in list(range(self.t_addr, text_start, 4)) + list(range(text_end, self.img_end, 4)):
            v = self.rd32(addr)
            if text_start <= v < text_end and (v & 3) == 0:
                data_ptrs.add(v)

        # 4. Seed functions from entry table, jal targets, and prologues
        funcs: set[int] = set(seed_funcs)
        funcs.add(text_start)
        branch_targets: set[int] = set()

        for addr in range(text_start, text_end, 4):
            w = self.rd32(addr)
            op = (w >> 26) & 0x3F
            if op == 3:  # jal
                t = ((addr + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
                if text_start <= t < text_end:
                    funcs.add(t)
            elif op == 2:  # j
                t = ((addr + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
                branch_targets.add(t)
            elif op in (1, 4, 5, 6, 7):
                t = addr + 4 + (s16(w & 0xFFFF) << 2)
                branch_targets.add(t)

        for addr in range(text_start, text_end, 4):
            w = self.rd32(addr)
            if (w & 0xFFFF8000) == 0x27BD8000 and addr not in branch_targets:
                if addr == text_start or not is_branch_or_jump(self.rd32(addr - 4)):
                    funcs.add(addr)

        # 5. Scan jr $ra + delay slot -> next function start (same heuristic as MipsLifter)
        max_branch_from_prev = text_start
        has_indirect_jr = False
        for addr in range(text_start, text_end - 8, 4):
            if addr in funcs:
                max_branch_from_prev = addr
                has_indirect_jr = False
            w = self.rd32(addr)
            op = (w >> 26) & 0x3F
            if op in (1, 4, 5, 6, 7):
                t = addr + 4 + (s16(w & 0xFFFF) << 2)
                if t > max_branch_from_prev:
                    max_branch_from_prev = t
            elif op == 2:
                t = ((addr + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
                if text_start <= t < text_end and t > max_branch_from_prev and (t - addr) < 0x1000:
                    max_branch_from_prev = t
            elif op == 0 and (w & 0x3F) == 8:
                if ((w >> 21) & 0x1F) != 31:
                    has_indirect_jr = True

            if w == 0x03E00008:
                nxt = addr + 8
                while nxt < text_end and self.rd32(nxt) == 0:
                    nxt += 4
                if nxt < text_end and nxt not in funcs and nxt not in branch_targets:
                    if nxt > max_branch_from_prev and not has_indirect_jr:
                        funcs.add(nxt)
                    elif nxt > max_branch_from_prev and (
                        nxt in data_ptrs or (self.rd32(nxt) & 0xFFFF0000) == 0x27BD0000
                    ):
                        funcs.add(nxt)

        # Ensure all .data/.rdata pointers into .text (function tables & cross-split switch targets)
        # are dispatchable entries before running the branch/jump fixed-point closure.
        funcs.update(p for p in data_ptrs if text_start <= p < text_end)

        # Fixed-point closure: any branch/j jumping outside its [s, e) into [text_start, text_end)
        # must be a dispatchable function entry so ps1_call_indirect(cpu, t) never misses.
        while True:
            sorted_starts = sorted(f for f in funcs if text_start <= f < text_end)
            ranges = [
                (s, sorted_starts[i + 1] if i + 1 < len(sorted_starts) else text_end)
                for i, s in enumerate(sorted_starts)
            ]
            new_funcs: set[int] = set()
            for s, e in ranges:
                for addr in range(s, e, 4):
                    w = self.rd32(addr)
                    op = (w >> 26) & 0x3F
                    if op == 2:
                        t = ((addr + 4) & 0xF0000000) | ((w & 0x03FFFFFF) << 2)
                    elif op in (1, 4, 5, 6, 7):
                        t = addr + 4 + (s16(w & 0xFFFF) << 2)
                    else:
                        continue
                    if text_start <= t < text_end and not (s <= t < e) and t not in funcs:
                        new_funcs.add(t)
            if not new_funcs:
                break
            funcs.update(new_funcs)
        return ranges, data_ptrs, text_start, text_end


def c_ident(name: str) -> str:
    return "".join(ch if (ch.isalnum() or ch == "_") else "_" for ch in name)


_SUB_CALL_RE = re.compile(r"\bsub_([0-9A-F]{8})\(cpu\)")
_LBL_RE = re.compile(r"\bL_[0-9A-F]{8}\b")


def normalize_dedup_body(fn_code: str) -> tuple[str | None, str]:
    """Return (canonical_key, dispatch_rewritten_body) so identical overlay funcs can deduplicate."""
    nl = fn_code.find("\n")
    if nl < 0:
        return None, ""
    body = fn_code[nl + 1 :]
    rewritten = _SUB_CALL_RE.sub(r"ps1_overlay_dispatch(cpu, 0x\1u)", body)
    lbl_map: dict[str, str] = {}

    def _rep(m: re.Match) -> str:
        k = m.group(0)
        if k not in lbl_map:
            lbl_map[k] = f"L_{len(lbl_map)}"
        return lbl_map[k]

    return _LBL_RE.sub(_rep, rewritten), rewritten


def lift_overlay_in_memory(
    stage: str,
    ovl_bytes: bytes,
    load_addr: int,
    entry_mode: str = "generic",
    extra_funcs: list[int] | set[int] | None = None,
    text_start: int | None = None,
    text_end: int | None = None,
) -> dict:
    ident = c_ident(stage)
    lifter = OverlayLifter(
        ovl_bytes,
        load_addr=load_addr,
        entry_mode=entry_mode,
        extra_funcs=extra_funcs,
        text_start=text_start,
        text_end=text_end,
    )
    ranges, data_ptrs, t_start, t_end = lifter.discover_overlay_functions()
    func_set = {s for s, _ in ranges}

    funcs: list[tuple[int, str, str | None, str]] = []
    for s, e in ranges:
        fn_code = lifter.lift_function(s, e, func_set, data_ptrs)
        norm, rewritten = normalize_dedup_body(fn_code)
        funcs.append((s, fn_code, norm, rewritten))

    crc32 = zlib.crc32(ovl_bytes) & 0xFFFFFFFF
    head_words = list(struct.unpack_from("<4I", lifter.image, 0)) if len(lifter.image) >= 16 else [0, 0, 0, 0]

    return {
        "stage": stage,
        "ident": ident,
        "load_addr": load_addr,
        "size": len(ovl_bytes),
        "crc32": crc32,
        "head_words": head_words,
        "func_count": len(ranges),
        "insns": lifter.total_insns,
        "unsupported": lifter.unsupported,
        "text_start": t_start,
        "text_end": t_end,
        "funcs": funcs,
    }


def write_overlays(results: list[dict], out_dir: Path, prefix: str = "", dedup: bool = True) -> tuple[int, int]:
    """Write lifted overlay .c/.h files, deduplicating identical functions across overlays when enabled."""
    hdr_name = f"{prefix}recomp_funcs.h"
    sh_hdr_name = f"{prefix}ovl_shared.h"

    body_counts: dict[str, int] = {}
    body_sample: dict[str, str] = {}
    if dedup:
        for r in results:
            for _, _, norm, rewritten in r["funcs"]:
                if norm is not None:
                    body_counts[norm] = body_counts.get(norm, 0) + 1
                    if norm not in body_sample:
                        body_sample[norm] = rewritten

    shared_map: dict[str, str] = {}
    shared_list: list[tuple[str, str]] = []
    if dedup:
        for norm, cnt in body_counts.items():
            if cnt >= 2:
                sh_name = f"{prefix}ovl_sh_{len(shared_list):05d}"
                shared_map[norm] = sh_name
                sh_code = f"void {sh_name}(Ps1Cpu *cpu) {{\n" + body_sample[norm]
                shared_list.append((sh_name, sh_code))

    sh_guard = f"{prefix.upper()}OVL_SHARED_H"
    sh_h_lines = [
        f"#ifndef {sh_guard}",
        f"#define {sh_guard}",
        f'#include "{hdr_name}"',
        '#include "ps1_overlay.h"',
        "",
    ]
    for sh_name, _ in shared_list:
        sh_h_lines.append(f"void {sh_name}(Ps1Cpu *cpu);")
    sh_h_lines.extend(["", f"#endif /* {sh_guard} */", ""])
    (out_dir / sh_hdr_name).write_text("\n".join(sh_h_lines), encoding="utf-8")

    for old_f in out_dir.glob(f"{prefix}ovl_shared_*.c"):
        old_f.unlink()

    if shared_list:
        SH_CHUNK = 250
        for idx in range(0, len(shared_list), SH_CHUNK):
            chunk = shared_list[idx : idx + SH_CHUNK]
            c_lines = [
                "/* Auto-generated shared overlay functions by tools/lift_overlays.py - DO NOT EDIT */",
                f'#include "{sh_hdr_name}"',
                "",
            ]
            for _, sh_code in chunk:
                c_lines.append(sh_code)
                c_lines.append("")
            (out_dir / f"{prefix}ovl_shared_{idx // SH_CHUNK:02d}.c").write_text("\n".join(c_lines), encoding="utf-8")

    dedup_refs = 0
    for r in results:
        ident = r["ident"]
        stage = r["stage"]
        c_lines = [
            f"/* Auto-generated by tools/lift_overlays.py for overlay '{stage}' - DO NOT EDIT */",
            f'#include "{sh_hdr_name}"',
            "",
        ]
        local_funcs: list[tuple[int, str]] = []
        table_syms: list[tuple[int, str]] = []
        for s, fn_code, norm, _ in r["funcs"]:
            if dedup and norm is not None and norm in shared_map:
                sh_name = shared_map[norm]
                c_lines.append(f"#define sub_{s:08X} {sh_name}")
                table_syms.append((s, sh_name))
                dedup_refs += 1
            else:
                c_lines.append(f"static void sub_{s:08X}(Ps1Cpu *cpu);")
                local_funcs.append((s, fn_code))
                table_syms.append((s, f"sub_{s:08X}"))
        c_lines.append("")

        for _, fn_code in local_funcs:
            c_lines.append("static " + fn_code)
            c_lines.append("")

        c_lines.append(f"const Ps1FuncEntry {prefix}ovl_{ident}_table[] = {{")
        for s, sym in table_syms:
            c_lines.append(f"    {{ 0x{s:08X}u, {sym} }},")
        c_lines.append("};")
        c_lines.append("")
        c_lines.append(f"const uint32_t {prefix}ovl_{ident}_table_count = {len(table_syms)}u;")
        c_lines.append("")

        c_path = out_dir / f"{prefix}ovl_{ident}.c"
        c_path.write_text("\n".join(c_lines), encoding="utf-8")
        r["file"] = c_path.name

    return len(shared_list), dedup_refs


def write_registry(entries: list[dict], out_dir: Path, default_load_addr: int, prefix: str = "") -> None:
    guard = f"{prefix.upper()}OVERLAY_REGISTRY_H"
    hdr_name = f"{prefix}overlay_registry.h"
    recomp_hdr = f"{prefix}recomp_funcs.h"
    h_lines = [
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "#include <stdint.h>",
        f'#include "{recomp_hdr}"',
        "",
        f"#define {prefix.upper()}PS1_OVERLAY_LOAD_ADDR 0x{default_load_addr:08X}u",
        "",
        "#ifndef PS1_OVERLAY_ENTRY_DEFINED",
        "#define PS1_OVERLAY_ENTRY_DEFINED",
        "typedef struct {",
        "    const char *name;",
        "    uint32_t load_addr;",
        "    uint32_t size;",
        "    uint32_t crc32;",
        "    uint32_t head_words[4];",
        "    const Ps1FuncEntry *table;",
        "    uint32_t count;",
        "} Ps1OverlayEntry;",
        "#endif /* PS1_OVERLAY_ENTRY_DEFINED */",
        "",
        f"extern const Ps1OverlayEntry ps1_{prefix}overlay_registry[];",
        f"extern const uint32_t ps1_{prefix}overlay_registry_count;",
        "",
        f"#endif /* {guard} */",
        "",
    ]
    (out_dir / hdr_name).write_text("\n".join(h_lines), encoding="utf-8")

    c_lines = [
        "/* Auto-generated by tools/lift_overlays.py - DO NOT EDIT */",
        f'#include "{hdr_name}"',
        "",
    ]
    for e in entries:
        ident = e["ident"]
        c_lines.append(f"extern const Ps1FuncEntry {prefix}ovl_{ident}_table[];")
        c_lines.append(f"extern const uint32_t {prefix}ovl_{ident}_table_count;")
    c_lines.append("")
    c_lines.append(f"const Ps1OverlayEntry ps1_{prefix}overlay_registry[] = {{")
    for e in entries:
        ident = e["ident"]
        hw = ", ".join(f"0x{w:08X}u" for w in e["head_words"])
        c_lines.append(
            f'    {{ "{e["stage"]}", 0x{e["load_addr"]:08X}u, {e["size"]}u, '
            f'0x{e["crc32"]:08X}u, {{ {hw} }}, {prefix}ovl_{ident}_table, {e["func_count"]}u }},'
        )
    c_lines.extend([
        "};",
        "",
        f"const uint32_t ps1_{prefix}overlay_registry_count = {len(entries)}u;",
        "",
    ])
    (out_dir / f"{prefix}overlay_registry.c").write_text("\n".join(c_lines), encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Lift PS1 overlay binaries to C.")
    parser.add_argument("--overlays-dir", type=Path, default=Path("assets/disc1/overlays"))
    parser.add_argument("--out", type=Path, default=Path("src/recomp/overlays"))
    parser.add_argument("--config", type=Path, default=None, help="Optional game_config.json path")
    parser.add_argument("--load-addr", type=parse_addr, default=None, help="Default overlay RAM load address")
    parser.add_argument(
        "--entry-mode",
        choices=("generic", "mgs_chara", "manifest"),
        default=None,
        help="Overlay entry discovery mode (default: generic)",
    )
    parser.add_argument("--extra-funcs", action="append", default=[], help="Comma-separated entry addresses or hint file")
    parser.add_argument("--prefix", type=str, default="", help="Symbol/header prefix for multi-EXE builds")
    parser.add_argument("--no-dedup", action="store_true", help="Disable cross-overlay function deduplication")
    args = parser.parse_args()

    cfg: dict = {}
    if args.config is not None:
        cfg = json.loads(args.config.read_text(encoding="utf-8"))
    ovl_cfg = cfg.get("overlays", {}) if isinstance(cfg.get("overlays"), dict) else {}

    default_load_addr = args.load_addr
    if default_load_addr is None:
        default_load_addr = parse_addr(ovl_cfg["load_addr"]) if ovl_cfg.get("load_addr") is not None else DEFAULT_OVERLAY_LOAD_ADDR

    entry_mode = args.entry_mode
    if entry_mode is None:
        entry_mode = ovl_cfg.get("entry_mode", "generic")

    dedup = not args.no_dedup
    if not args.no_dedup and "dedup_functions" in ovl_cfg:
        dedup = bool(ovl_cfg["dedup_functions"])

    cli_extra_funcs = load_extra_funcs(args.extra_funcs)
    for item in ovl_cfg.get("extra_funcs", []):
        cli_extra_funcs.append(parse_addr(item))

    manifest_path = args.overlays_dir / "overlays.json"
    ovl_items: list[dict] = []
    if manifest_path.exists():
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))["overlays"]
        for m in manifest:
            stage_name = m.get("stage") or m.get("name") or Path(m["file"]).stem
            per_extra = list(cli_extra_funcs)
            for ep in m.get("entry_points", []):
                per_extra.append(parse_addr(ep))
            ovl_items.append({
                "stage": stage_name,
                "path": args.overlays_dir / m["file"],
                "load_addr": parse_addr(m["load_addr"]) if m.get("load_addr") is not None else default_load_addr,
                "extra_funcs": per_extra,
                "text_start": parse_addr(m["text_start"]) if m.get("text_start") is not None else None,
                "text_end": parse_addr(m["text_end"]) if m.get("text_end") is not None else None,
            })
    else:
        seen_paths: set[Path] = set()
        candidates: list[Path] = []
        for p in sorted(args.overlays_dir.iterdir()):
            if p.is_file() and p.suffix.lower() in (".bin", ".exe", ".ovl"):
                if p not in seen_paths:
                    seen_paths.add(p)
                    candidates.append(p)
        for p in candidates:
            ovl_items.append({
                "stage": p.stem.lower(),
                "path": p,
                "load_addr": default_load_addr,
                "load_addr_explicit": False,
                "extra_funcs": list(cli_extra_funcs),
                "text_start": None,
                "text_end": None,
            })

    args.out.mkdir(parents=True, exist_ok=True)
    results = []
    total_funcs = 0
    total_insns = 0
    total_unsup = 0

    for item in ovl_items:
        ovl_bytes = item["path"].read_bytes()
        load_addr = item["load_addr"]
        extra_funcs = list(item["extra_funcs"])
        if len(ovl_bytes) >= 0x800 and ovl_bytes[:8] == b"PS-X EXE":
            exe_entry, _exe_gp, exe_t_addr, exe_t_size = struct.unpack_from("<IIII", ovl_bytes, 0x10)
            if not item.get("load_addr_explicit", True):
                load_addr = exe_t_addr
            ovl_bytes = ovl_bytes[0x800 : 0x800 + exe_t_size]
            if exe_entry and (exe_entry & 3) == 0:
                extra_funcs.append(exe_entry)
        res = lift_overlay_in_memory(
            item["stage"],
            ovl_bytes,
            load_addr=load_addr,
            entry_mode=entry_mode,
            extra_funcs=extra_funcs,
            text_start=item["text_start"],
            text_end=item["text_end"],
        )
        results.append(res)
        total_funcs += res["func_count"]
        total_insns += res["insns"]
        total_unsup += len(res["unsupported"])

    sh_unique, dedup_refs = write_overlays(results, args.out, prefix=args.prefix, dedup=dedup)
    write_registry(results, args.out, default_load_addr=default_load_addr, prefix=args.prefix)

    print(f"Lifted {len(results)} overlays to {args.out} (mode='{entry_mode}', prefix='{args.prefix}', dedup={dedup}):")
    print(f"  Default load addr: 0x{default_load_addr:08X}")
    print(f"  Total functions:   {total_funcs} (deduped {dedup_refs} -> {sh_unique} shared)")
    print(f"  Total insns:       {total_insns}")
    print(f"  Unsupported ops:   {total_unsup}")
    if total_unsup:
        shown = 0
        for r in results:
            for addr, w in r["unsupported"]:
                print(f"    {r['stage']} 0x{addr:08X}: 0x{w:08X}")
                shown += 1
                if shown >= 20:
                    break
            if shown >= 20:
                break
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
