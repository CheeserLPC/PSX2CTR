#!/usr/bin/env python3
"""
p2c_pack.py - Pack a linked ARMv6K ELF (-Wl,-q -T payload.ld) into a PSX2CTR .p2c payload.

Supports both user-built game payloads (game.p2c) and OTA open-source hooks (hooks.p2c).
"""

import argparse
import hashlib
import re
import struct
import sys
from pathlib import Path

P2C_FILE_MAGIC = 0x46433250  # "P2CF"
P2C_FORMAT_VERSION = 1
P2C_HEADER_SIZE = 140
PS1_ABI_MAJOR = 1
PS1_ABI_MINOR = 1

P2C_FLAG_GAME = 1 << 0
P2C_FLAG_HOOKS = 1 << 1

P2C_SEG_TEXT = 0
P2C_SEG_RODATA = 1
P2C_SEG_RW = 2

P2C_RELOC_ABS32 = 0
P2C_RELOC_REL32 = 1
P2C_RELOC_PREL31 = 2

# ELF32 constants
ET_EXEC = 2
EM_ARM = 40
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_RELA = 4
SHT_NOBITS = 8
SHT_REL = 9

SHN_UNDEF = 0
SHN_LORESERVE = 0xFF00
SHN_ABS = 0xFFF1
SHN_COMMON = 0xFFF2

STB_LOCAL = 0
STB_GLOBAL = 1
STB_WEAK = 2

# ARM relocation types
R_ARM_NONE = 0
R_ARM_PC24 = 1
R_ARM_ABS32 = 2
R_ARM_REL32 = 3
R_ARM_CALL = 28
R_ARM_JUMP24 = 29
R_ARM_TARGET1 = 38
R_ARM_V4BX = 40
R_ARM_PREL31 = 42

ARM_LDR_PC_MINUS_4 = 0xE51FF004

FORBIDDEN_SYMBOLS = {
    "_impure_ptr",
    "__aeabi_read_tp",
    "_sbrk",
    "_exit",
    "exit",
    "abort",
}

PS1_FUNC_SYM_RE = re.compile(r"^(?:sub|func|__p2c_sym)_([0-9A-Fa-f]{8})$")
IMPORT_MACRO_RE = re.compile(
    r"^\s*PS1_ABI_IMPORT\(\s*(\d+)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*,\s*([A-Za-z_][A-Za-z0-9_]*)\s*\)"
)


def align4(n: int) -> int:
    return (n + 3) & ~3


def parse_imports_header(path: Path) -> dict[str, int]:
    imports: dict[str, int] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        m = IMPORT_MACRO_RE.match(line)
        if m:
            idx = int(m.group(1))
            sym = m.group(2)
            imports[sym] = idx
    if not imports:
        raise ValueError(f"No PS1_ABI_IMPORT entries parsed from {path}")
    return imports


def get_cstr(buf: bytes, off: int) -> str:
    end = buf.find(b"\x00", off)
    if end < 0:
        end = len(buf)
    return buf[off:end].decode("ascii", errors="replace")


def parse_elf(elf_bytes: bytes):
    if len(elf_bytes) < 52 or elf_bytes[:4] != b"\x7fELF":
        raise ValueError("Input is not an ELF file")
    ei_class, ei_data = elf_bytes[4], elf_bytes[5]
    if ei_class != 1 or ei_data != 1:
        raise ValueError("Expected ELF32 little-endian")

    e_type, e_machine, _e_ver, _e_entry, _e_phoff, e_shoff, _e_flags, _e_ehsize, \
        _e_phentsize, _e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from(
            "<HHIIIIIHHHHHH", elf_bytes, 16
        )
    if e_machine != EM_ARM:
        raise ValueError(f"Expected EM_ARM ({EM_ARM}), got {e_machine}")

    raw_secs = []
    for i in range(e_shnum):
        off = e_shoff + i * e_shentsize
        fields = struct.unpack_from("<IIIIIIIIII", elf_bytes, off)
        raw_secs.append({
            "index": i,
            "sh_name": fields[0],
            "sh_type": fields[1],
            "sh_flags": fields[2],
            "sh_addr": fields[3],
            "sh_offset": fields[4],
            "sh_size": fields[5],
            "sh_link": fields[6],
            "sh_info": fields[7],
            "sh_addralign": fields[8],
            "sh_entsize": fields[9],
        })

    shstr_sec = raw_secs[e_shstrndx]
    shstr = elf_bytes[shstr_sec["sh_offset"]:shstr_sec["sh_offset"] + shstr_sec["sh_size"]]
    for s in raw_secs:
        s["name"] = get_cstr(shstr, s["sh_name"])
        if s["sh_type"] != SHT_NOBITS and s["sh_size"] > 0:
            s["data"] = bytearray(elf_bytes[s["sh_offset"]:s["sh_offset"] + s["sh_size"]])
        else:
            s["data"] = bytearray()

    sec_by_name = {s["name"]: s for s in raw_secs}

    symtab_sec = None
    for s in raw_secs:
        if s["sh_type"] == SHT_SYMTAB:
            symtab_sec = s
            break
    if symtab_sec is None:
        raise ValueError("ELF missing .symtab (do not strip before p2c_pack.py)")

    strtab_sec = raw_secs[symtab_sec["sh_link"]]
    strtab = bytes(strtab_sec["data"])

    syms = []
    ent_sz = symtab_sec["sh_entsize"] or 16
    num_syms = symtab_sec["sh_size"] // ent_sz
    for i in range(num_syms):
        st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from(
            "<IIIBBH", symtab_sec["data"], i * ent_sz
        )
        syms.append({
            "index": i,
            "name": get_cstr(strtab, st_name),
            "value": st_value,
            "size": st_size,
            "bind": st_info >> 4,
            "type": st_info & 0xF,
            "other": st_other,
            "shndx": st_shndx,
        })

    return raw_secs, sec_by_name, syms


def pack_p2c(
    elf_path: Path,
    out_path: Path,
    game_id: str,
    kind: str,
    imports_path: Path,
    exe_specs: list[str],
    abi_minor: int = PS1_ABI_MINOR,
) -> None:
    imports_map = parse_imports_header(imports_path)
    elf_bytes = elf_path.read_bytes()
    raw_secs, sec_by_name, syms = parse_elf(elf_bytes)

    # Guard 1: forbid TLS and static constructor sections
    for bad_sec in (".tdata", ".tbss", ".init_array", ".preinit_array", ".ctors"):
        s = sec_by_name.get(bad_sec)
        if s is not None and s["sh_size"] > 0:
            raise ValueError(f"Forbidden non-empty section {bad_sec} ({s['sh_size']} bytes) in payload ELF")

    # Guard 2: forbid undefined strong symbols and newlib/TLS runtime references
    for sym in syms[1:]:
        if sym["name"] in FORBIDDEN_SYMBOLS:
            raise ValueError(f"Forbidden symbol referenced/defined in payload: {sym['name']}")
        if sym["shndx"] == SHN_UNDEF and sym["name"]:
            if sym["bind"] != STB_WEAK:
                raise ValueError(f"Unresolved strong undefined symbol in payload: {sym['name']}")

    text_sec = sec_by_name.get(".text")
    ro_sec = sec_by_name.get(".rodata")
    data_sec = sec_by_name.get(".data")
    bss_sec = sec_by_name.get(".bss")

    if text_sec is None or ro_sec is None:
        raise ValueError("Payload ELF must contain .text and .rodata sections")

    text_vma = text_sec["sh_addr"]
    ro_vma = ro_sec["sh_addr"]
    if data_sec is not None and data_sec["sh_size"] > 0:
        rw_vma = data_sec["sh_addr"]
        data_bytes = bytearray(data_sec["data"])
    elif bss_sec is not None and bss_sec["sh_size"] > 0:
        rw_vma = bss_sec["sh_addr"]
        data_bytes = bytearray()
    else:
        rw_vma = data_sec["sh_addr"] if data_sec is not None else (ro_vma + ro_sec["sh_size"])
        data_bytes = bytearray()

    text_bytes = bytearray(text_sec["data"])
    ro_bytes = bytearray(ro_sec["data"])

    # Compute exact contiguous RW layout: .data followed by optional alignment gap + .bss
    if bss_sec is not None and bss_sec["sh_size"] > 0:
        bss_end_vma = bss_sec["sh_addr"] + bss_sec["sh_size"]
        if bss_sec["sh_addr"] < rw_vma + len(data_bytes):
            raise ValueError(".bss overlaps .data in payload ELF")
        # Pad data_bytes only if there's an alignment gap between .data end and .bss start;
        # zero-filled gap is included in bss_size seamlessly.
        total_rw_size = bss_end_vma - rw_vma
        bss_size = total_rw_size - len(data_bytes)
    else:
        bss_size = 0

    seg_vma = [text_vma, ro_vma, rw_vma]
    seg_bytes = [text_bytes, ro_bytes, data_bytes]

    # Map section index -> P2C segment index (0=text, 1=rodata, 2=rw)
    shndx_to_seg: dict[int, int] = {}
    shndx_to_seg[text_sec["index"]] = P2C_SEG_TEXT
    shndx_to_seg[ro_sec["index"]] = P2C_SEG_RODATA
    if data_sec is not None:
        shndx_to_seg[data_sec["index"]] = P2C_SEG_RW
    if bss_sec is not None:
        shndx_to_seg[bss_sec["index"]] = P2C_SEG_RW

    # Locate ps1_game_module in .rodata
    mod_sym = None
    for sym in syms:
        if sym["name"] == "ps1_game_module" and sym["shndx"] == ro_sec["index"]:
            mod_sym = sym
            break
    if mod_sym is None:
        raise ValueError("Payload ELF missing global 'ps1_game_module' in .rodata")
    module_ro_off = mod_sym["value"] - ro_vma

    # Identify surviving import veneer stubs in .text
    stubs: list[tuple[int, int]] = []
    stub_sym_to_idx: dict[str, int] = {}
    seen_stub_offs: set[int] = set()
    for sym in syms:
        if sym["shndx"] == text_sec["index"] and sym["name"] in imports_map:
            stub_off = sym["value"] - text_vma
            if stub_off + 8 > len(text_bytes):
                raise ValueError(f"Import stub {sym['name']} truncated at text+0x{stub_off:X}")
            ins0 = struct.unpack_from("<I", text_bytes, stub_off)[0]
            if ins0 != ARM_LDR_PC_MINUS_4:
                raise ValueError(
                    f"Import stub {sym['name']} at text+0x{stub_off:X} has word 0x{ins0:08X}, "
                    f"expected ldr pc,[pc,#-4] (0x{ARM_LDR_PC_MINUS_4:08X})"
                )
            imp_idx = imports_map[sym["name"]]
            stub_sym_to_idx[sym["name"]] = imp_idx
            if stub_off not in seen_stub_offs:
                seen_stub_offs.add(stub_off)
                stubs.append((stub_off, imp_idx))
    stubs.sort(key=lambda x: x[0])

    # Extract {ps1_pc, text_off, func_size} symbol table for load-time detours
    pc_syms_by_pc: dict[int, tuple[int, int]] = {}
    for sym in syms:
        if sym["shndx"] != text_sec["index"] or not sym["name"]:
            continue
        m = PS1_FUNC_SYM_RE.match(sym["name"])
        if m:
            ps1_pc = int(m.group(1), 16)
            t_off = sym["value"] - text_vma
            f_sz = sym["size"]
            pc_syms_by_pc[ps1_pc] = (t_off, f_sz)
    pc_syms = sorted((pc, off, sz) for pc, (off, sz) in pc_syms_by_pc.items())

    # Process all SHT_REL relocation sections targeting our 3 load segments
    relocs: list[int] = []
    binds: list[tuple[int, int]] = []

    for sec in raw_secs:
        if sec["sh_type"] == SHT_RELA:
            target_shndx = sec["sh_info"]
            if target_shndx in shndx_to_seg:
                raise ValueError(f"Unexpected SHT_RELA section {sec['name']} (expected SHT_REL for ARM EABI)")
            continue
        if sec["sh_type"] != SHT_REL:
            continue
        target_shndx = sec["sh_info"]
        if target_shndx not in shndx_to_seg:
            continue

        loc_seg = shndx_to_seg[target_shndx]
        loc_buf = seg_bytes[loc_seg]
        sec_vma_delta = raw_secs[target_shndx]["sh_addr"] - seg_vma[loc_seg]
        ent_sz = sec["sh_entsize"] or 8
        count = sec["sh_size"] // ent_sz

        for i in range(count):
            r_offset, r_info = struct.unpack_from("<II", sec["data"], i * ent_sz)
            r_type = r_info & 0xFF
            r_sym = r_info >> 8
            sym = syms[r_sym]
            # In ET_EXEC with --emit-relocs, r_offset is the VMA in the output section
            loc_off = (r_offset - seg_vma[loc_seg]) if r_offset >= seg_vma[loc_seg] else (r_offset + sec_vma_delta)

            if r_type in (R_ARM_NONE, R_ARM_V4BX):
                continue

            if r_type in (R_ARM_ABS32, R_ARM_TARGET1):
                if sym["shndx"] == SHN_UNDEF:
                    if sym["bind"] == STB_WEAK:
                        # Weak undefined hook symbol -> remains NULL, no reloc emitted
                        struct.pack_into("<I", loc_buf, loc_off, 0)
                        continue
                    raise ValueError(f"Strong undefined symbol {sym['name']} in ABS32 reloc")
                if sym["shndx"] == SHN_ABS:
                    continue
                if sym["shndx"] not in shndx_to_seg:
                    raise ValueError(
                        f"ABS32 reloc in {sec['name']}+0x{loc_off:X} targets unmapped section "
                        f"shndx={sym['shndx']} ({sym['name']})"
                    )
                t_seg = shndx_to_seg[sym["shndx"]]
                cur_val = struct.unpack_from("<I", loc_buf, loc_off)[0]
                rel_val = (cur_val - seg_vma[t_seg]) & 0xFFFFFFFF
                struct.pack_into("<I", loc_buf, loc_off, rel_val)
                if loc_off >= (1 << 26):
                    raise ValueError(f"Reloc offset 0x{loc_off:X} exceeds 64 MB limit")
                info = (
                    (loc_off & 0x03FFFFFF)
                    | ((loc_seg & 3) << 26)
                    | ((t_seg & 3) << 28)
                    | ((P2C_RELOC_ABS32 & 3) << 30)
                )
                relocs.append(info)

            elif r_type in (R_ARM_REL32, R_ARM_PREL31):
                if sym["shndx"] == SHN_UNDEF or sym["shndx"] == SHN_ABS:
                    continue
                if sym["shndx"] not in shndx_to_seg:
                    raise ValueError(f"REL32/PREL31 targets unmapped shndx={sym['shndx']} ({sym['name']})")
                t_seg = shndx_to_seg[sym["shndx"]]
                if t_seg == loc_seg:
                    # Intra-segment relative offset does not change when segment moves
                    continue
                delta_vma = seg_vma[t_seg] - seg_vma[loc_seg]
                cur_val = struct.unpack_from("<I", loc_buf, loc_off)[0]
                if r_type == R_ARM_REL32:
                    new_val = (cur_val - delta_vma) & 0xFFFFFFFF
                    struct.pack_into("<I", loc_buf, loc_off, new_val)
                    rkind = P2C_RELOC_REL32
                else:
                    hi_bit = cur_val & 0x80000000
                    s31 = cur_val & 0x7FFFFFFF
                    if s31 & 0x40000000:
                        s31 -= 0x80000000
                    new_s31 = (s31 - delta_vma) & 0x7FFFFFFF
                    struct.pack_into("<I", loc_buf, loc_off, hi_bit | new_s31)
                    rkind = P2C_RELOC_PREL31
                info = (
                    (loc_off & 0x03FFFFFF)
                    | ((loc_seg & 3) << 26)
                    | ((t_seg & 3) << 28)
                    | ((rkind & 3) << 30)
                )
                relocs.append(info)

            elif r_type in (R_ARM_CALL, R_ARM_JUMP24, R_ARM_PC24):
                if loc_seg != P2C_SEG_TEXT:
                    raise ValueError(f"Branch reloc type {r_type} outside .text")
                if sym["name"] in stub_sym_to_idx:
                    ins = struct.unpack_from("<I", loc_buf, loc_off)[0]
                    if (ins & 0x0E000000) != 0x0A000000:
                        raise ValueError(
                            f"Direct-bind site text+0x{loc_off:X} for {sym['name']} is not ARM B/BL (0x{ins:08X})"
                        )
                    binds.append((loc_off, stub_sym_to_idx[sym["name"]]))
                elif sym["shndx"] == text_sec["index"]:
                    # Intra-.text direct branch, already resolved by ld
                    continue
                elif sym["shndx"] == SHN_UNDEF and sym["bind"] == STB_WEAK:
                    continue
                else:
                    raise ValueError(
                        f"Branch reloc in .text+0x{loc_off:X} targets non-.text symbol "
                        f"{sym['name']} (shndx={sym['shndx']})"
                    )
            else:
                raise ValueError(
                    f"Unsupported ARM relocation type {r_type} in {sec['name']}+0x{loc_off:X} "
                    f"for symbol '{sym['name']}'"
                )

    binds.sort(key=lambda x: x[0])

    # Load optional boot-only PS-X EXEs for the unmapped tail
    exe_blobs: list[tuple[int, str, bytes]] = []
    for spec in exe_specs:
        parts = spec.split(":", 2)
        if len(parts) == 2:
            disc_num = int(parts[0])
            p = Path(parts[1])
            exe_name = p.name
        elif len(parts) == 3:
            disc_num = int(parts[0])
            exe_name = parts[1]
            p = Path(parts[2])
        else:
            raise ValueError(f"Invalid --exe spec '{spec}', expected disc_num:path or disc_num:name:path")
        blob = p.read_bytes()
        if len(blob) < 2048 or blob[:8] != b"PS-X EXE":
            raise ValueError(f"Boot EXE {p} does not have a valid PS-X EXE header")
        exe_blobs.append((disc_num, exe_name, blob))

    # Assemble file body (everything after the 140-byte P2cFileHeader)
    body = bytearray()

    def append_aligned(chunk: bytes | bytearray) -> int:
        pad = align4(len(body)) - len(body)
        if pad:
            body.extend(b"\x00" * pad)
        off = P2C_HEADER_SIZE + len(body)
        body.extend(chunk)
        return off

    text_file_off = append_aligned(text_bytes)
    rodata_file_off = append_aligned(ro_bytes)
    data_file_off = append_aligned(data_bytes)

    reloc_buf = bytearray()
    for info in relocs:
        reloc_buf.extend(struct.pack("<I", info))
    reloc_file_off = append_aligned(reloc_buf)

    stub_buf = bytearray()
    for stub_off, imp_idx in stubs:
        stub_buf.extend(struct.pack("<IHH", stub_off, imp_idx, 0))
    stub_file_off = append_aligned(stub_buf)

    bind_buf = bytearray()
    for call_off, imp_idx in binds:
        bind_buf.extend(struct.pack("<IHH", call_off, imp_idx, 0))
    bind_file_off = append_aligned(bind_buf)

    sym_buf = bytearray()
    for ps1_pc, t_off, f_sz in pc_syms:
        sym_buf.extend(struct.pack("<III", ps1_pc, t_off, f_sz))
    sym_file_off = append_aligned(sym_buf)

    # Reserve EXE table slot, then append EXE blobs so we know exact file offsets
    exe_table_pad = align4(len(body)) - len(body)
    if exe_table_pad:
        body.extend(b"\x00" * exe_table_pad)
    exe_table_file_off = P2C_HEADER_SIZE + len(body)
    exe_table_body_pos = len(body)
    body.extend(b"\x00" * (28 * len(exe_blobs)))

    exe_entries_packed = bytearray()
    for disc_num, exe_name, blob in exe_blobs:
        blob_file_off = append_aligned(blob)
        name_bytes = exe_name.encode("ascii")[:15].ljust(16, b"\x00")
        exe_entries_packed.extend(struct.pack("<I16sII", disc_num, name_bytes, blob_file_off, len(blob)))
    body[exe_table_body_pos:exe_table_body_pos + len(exe_entries_packed)] = exe_entries_packed

    total_file_size = P2C_HEADER_SIZE + len(body)
    digest = hashlib.sha256(body).digest()

    flags = P2C_FLAG_GAME if kind == "game" else P2C_FLAG_HOOKS
    gid_bytes = game_id.encode("ascii")[:15].ljust(16, b"\x00")

    header = struct.pack(
        "<IHHHH I 16s 4I 3I I 2I 2I 2I 2I 2I I 32s",
        P2C_FILE_MAGIC,
        P2C_FORMAT_VERSION,
        P2C_HEADER_SIZE,
        PS1_ABI_MAJOR,
        abi_minor,
        flags,
        gid_bytes,
        len(text_bytes),
        len(ro_bytes),
        len(data_bytes),
        bss_size,
        text_file_off,
        rodata_file_off,
        data_file_off,
        module_ro_off,
        reloc_file_off,
        len(relocs),
        stub_file_off,
        len(stubs),
        bind_file_off,
        len(binds),
        sym_file_off,
        len(pc_syms),
        exe_table_file_off,
        len(exe_blobs),
        total_file_size,
        digest,
    )
    assert len(header) == P2C_HEADER_SIZE

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(header + body)
    print(
        f"[p2c_pack] {out_path} ({total_file_size} B) kind={kind} id={game_id} "
        f"text={len(text_bytes)} ro={len(ro_bytes)} data={len(data_bytes)} bss={bss_size} "
        f"relocs={len(relocs)} stubs={len(stubs)} binds={len(binds)} syms={len(pc_syms)} "
        f"exes={len(exe_blobs)} sha256={digest.hex()[:12]}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack an ARMv6K payload ELF into a PSX2CTR .p2c file.")
    parser.add_argument("elf", type=Path, help="Input linked ELF (-Wl,-q -T payload.ld)")
    parser.add_argument("out", type=Path, help="Output .p2c file")
    parser.add_argument("--game-id", required=True, help="Short game ID (e.g. spyro, hello)")
    parser.add_argument("--kind", choices=["game", "hooks"], default="game", help="Module kind")
    parser.add_argument(
        "--imports",
        type=Path,
        default=Path(__file__).resolve().parent.parent / "runtime" / "ps1_abi_imports.h",
        help="Path to ps1_abi_imports.h",
    )
    parser.add_argument(
        "--exe",
        action="append",
        default=[],
        help="Optional boot-only PS-X EXE tail spec: disc_num:path or disc_num:name:path (repeatable)",
    )
    args = parser.parse_args()
    pack_p2c(args.elf, args.out, args.game_id, args.kind, args.imports, args.exe)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
