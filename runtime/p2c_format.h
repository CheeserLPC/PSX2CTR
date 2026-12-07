#ifndef P2C_FORMAT_H
#define P2C_FORMAT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * PSX2CTR Split Payload Container Format (.p2c)
 *
 * File layout:
 *   [P2cFileHeader]             (fixed size, little-endian)
 *   [.text bytes]               (text_size bytes, padded in file to 4-byte align)
 *   [.rodata bytes]             (rodata_size bytes, padded in file to 4-byte align)
 *   [.data bytes]               (data_size bytes, padded in file to 4-byte align)
 *   [P2cRelocEntry relocs[]]    (reloc_count entries)
 *   [P2cStubEntry  stubs[]]     (stub_count entries — surviving import veneers)
 *   [P2cBindEntry  binds[]]     (bind_count entries — direct BL/B import call sites)
 *   [P2cSymEntry   syms[]]      (sym_count entries — {ps1_pc, text_off, func_size})
 *   [P2cExeEntry   exes[]]      (exe_count entries — unmapped boot-only PS-X EXEs)
 *   [unmapped PS-X EXE blobs]   (referenced by P2cExeEntry.file_off/size)
 *
 * Integrity:
 *   sha256 in P2cFileHeader is computed over all bytes from header_size to EOF.
 */

#define P2C_FILE_MAGIC       0x46433250u /* "P2CF" little-endian */
#define P2C_FORMAT_VERSION   1u

/* Module kind flags in P2cFileHeader.flags */
#define P2C_FLAG_GAME        (1u << 0)   /* User-built lifted game payload (game.p2c) */
#define P2C_FLAG_HOOKS       (1u << 1)   /* Open-source OTA hooks override (hooks.p2c) */

/* Segment indices */
#define P2C_SEG_TEXT         0u
#define P2C_SEG_RODATA       1u
#define P2C_SEG_RW           2u          /* .data + .bss contiguous */

/* Relocation kinds */
#define P2C_RELOC_ABS32      0u          /* *(u32*)loc += target_base */
#define P2C_RELOC_REL32      1u          /* *(u32*)loc += (target_base - loc_base) */
#define P2C_RELOC_PREL31     2u          /* signed 31-bit relative offset */

typedef struct {
    uint32_t magic;              /* P2C_FILE_MAGIC */
    uint16_t format_version;     /* P2C_FORMAT_VERSION */
    uint16_t header_size;        /* sizeof(P2cFileHeader) */
    uint16_t abi_major;          /* Must match Runner PS1_ABI_MAJOR */
    uint16_t abi_minor;          /* Runner abi_minor >= payload abi_minor */
    uint32_t flags;              /* P2C_FLAG_* */
    char     game_id[16];        /* NUL-terminated ASCII ID, e.g. "spyro", "hello" */

    /* Segment sizes (unaligned payload sizes; loader page-aligns allocations) */
    uint32_t text_size;
    uint32_t rodata_size;
    uint32_t data_size;
    uint32_t bss_size;

    /* File offsets of payload segments */
    uint32_t text_file_off;
    uint32_t rodata_file_off;
    uint32_t data_file_off;

    /* Offset of Ps1GameModule struct inside .rodata (P2C_SEG_RODATA) */
    uint32_t module_ro_off;

    /* Table file offsets and counts */
    uint32_t reloc_file_off;
    uint32_t reloc_count;
    uint32_t stub_file_off;
    uint32_t stub_count;
    uint32_t bind_file_off;
    uint32_t bind_count;
    uint32_t sym_file_off;
    uint32_t sym_count;
    uint32_t exe_table_file_off;
    uint32_t exe_count;

    /* Total file size and SHA-256 of bytes [header_size .. total_file_size) */
    uint32_t total_file_size;
    uint8_t  sha256[32];
} P2cFileHeader;

/* Packed relocation entry (8 bytes) */
typedef struct {
    /*
     * info bitfield:
     *   bits [0..25] : byte offset within loc_seg (up to 64 MB per segment)
     *   bits [26..27]: loc_seg    (0=text, 1=rodata, 2=rw)
     *   bits [28..29]: target_seg (0=text, 1=rodata, 2=rw)
     *   bits [30..31]: kind       (P2C_RELOC_ABS32 / REL32 / PREL31)
     */
    uint32_t info;
} P2cRelocEntry;

#define P2C_RELOC_MAKE(loc_off, loc_seg, target_seg, kind) \
    (((uint32_t)(loc_off) & 0x03FFFFFFu) |                 \
     (((uint32_t)(loc_seg) & 3u) << 26) |                  \
     (((uint32_t)(target_seg) & 3u) << 28) |               \
     (((uint32_t)(kind) & 3u) << 30))

#define P2C_RELOC_OFF(info)        ((info) & 0x03FFFFFFu)
#define P2C_RELOC_LOC_SEG(info)    (((info) >> 26) & 3u)
#define P2C_RELOC_TARGET_SEG(info) (((info) >> 28) & 3u)
#define P2C_RELOC_KIND(info)       (((info) >> 30) & 3u)

/* Import veneer stub entry (8 bytes):
 * At text_rw + stub_off is:
 *   +0: ldr pc, [pc, #-4]   (0xE51FF004)
 *   +4: .word <filled by loader with runner import address>
 */
typedef struct {
    uint32_t stub_off;           /* Byte offset in .text of the 8-byte stub */
    uint16_t import_idx;         /* Index into Ps1RunnerApi import table */
    uint16_t reserved;
} P2cStubEntry;

/* Direct-BL / B call-site bind entry (8 bytes):
 * At text_rw + call_site_off is an ARM B/BL instruction currently targeting
 * the local import veneer stub. If the runner function is within ±32 MB of
 * (text_exec_va + call_site_off + 8), the loader patches the imm24 directly.
 */
typedef struct {
    uint32_t call_site_off;      /* Byte offset in .text of the ARM B/BL instruction */
    uint16_t import_idx;         /* Index into Ps1RunnerApi import table */
    uint16_t reserved;
} P2cBindEntry;

/* Lifted function symbol map entry (12 bytes), sorted by ps1_pc ascending.
 * Enables hooks.p2c to register load-time function detours on any lifted function.
 */
typedef struct {
    uint32_t ps1_pc;             /* Guest PS1 address (e.g. 0x8001ED5C) */
    uint32_t text_off;           /* Byte offset in .text of lifted function */
    uint32_t func_size;          /* ELF st_size in bytes (>= 8 required for detour) */
} P2cSymEntry;

/* Unmapped boot-only PS-X EXE entry (28 bytes) at the tail of game.p2c.
 * Streamed directly from SD into cpu->ram on boot or multi-disc swap.
 */
typedef struct {
    uint32_t disc_num;           /* 1..4 */
    char     exe_name[16];       /* e.g. "SCUS_942.28" */
    uint32_t file_off;           /* Byte offset in .p2c file */
    uint32_t size;               /* Exact byte length of PS-X EXE */
} P2cExeEntry;

#ifdef __cplusplus
}
#endif

#endif /* P2C_FORMAT_H */
