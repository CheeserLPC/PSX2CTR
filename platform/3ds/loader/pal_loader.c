#include "pal_loader.h"

#include <3ds.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(sizeof(P2cFileHeader) == 140, "P2cFileHeader must be 140 bytes");
_Static_assert(sizeof(P2cRelocEntry) == 4,   "P2cRelocEntry must be 4 bytes");
_Static_assert(sizeof(P2cStubEntry)  == 8,   "P2cStubEntry must be 8 bytes");
_Static_assert(sizeof(P2cBindEntry)  == 8,   "P2cBindEntry must be 8 bytes");
_Static_assert(sizeof(P2cSymEntry)   == 12,  "P2cSymEntry must be 12 bytes");
_Static_assert(sizeof(P2cExeEntry)   == 28,  "P2cExeEntry must be 28 bytes");

extern char __end__[];

/*
 * Override libctru's weak __system_allocateHeaps() so 178MB extended-memory CIAs
 * don't overflow the 96MB virtual heap window (OS_HEAP_AREA_BEGIN 0x08000000 ..
 * OS_HEAP_AREA_END 0x0E000000). Default libctru caps linear heap at 32MB and tries
 * to put the remaining ~145MB into 0x08000000, causing svcControlMemory to fail
 * and svcBreak() before main().
 */
extern u32   __ctru_heap;
extern u32   __ctru_heap_size;
extern u32   __ctru_linear_heap;
extern u32   __ctru_linear_heap_size;
extern char *fake_heap_start;
extern char *fake_heap_end;

void __system_allocateHeaps(void) {
    u32 tmp = 0;
    Handle reslimit = 0;
    s64 max_mem = 0, cur_mem = 0;
    ResourceLimitType reslimitType = RESLIMIT_COMMIT;

    Result rc = svcGetResourceLimit(&reslimit, CUR_PROCESS_HANDLE);
    if (R_FAILED(rc)) svcBreak(USERBREAK_PANIC);
    svcGetResourceLimitLimitValues(&max_mem, reslimit, &reslimitType, 1);
    svcGetResourceLimitCurrentValues(&cur_mem, reslimit, &reslimitType, 1);
    svcCloseHandle(reslimit);

    u32 avail = (u32)((max_mem - cur_mem) & ~0xFFFull);
    const u32 max_app_heap = (OS_HEAP_AREA_END - OS_HEAP_AREA_BEGIN) - 0x00200000u; /* 94 MB safe cap */

    u32 lin_sz = 32u * 1024u * 1024u;
    if (avail <= 48u * 1024u * 1024u) {
        lin_sz = (avail / 2u) & ~0xFFFull;
    }
    u32 heap_sz = (avail > lin_sz) ? (avail - lin_sz) : 0u;
    if (heap_sz > max_app_heap) {
        heap_sz = max_app_heap;
        lin_sz  = (avail - heap_sz) & ~0xFFFull;
    }

    __ctru_heap_size        = heap_sz;
    __ctru_linear_heap_size = lin_sz;

    rc = svcControlMemory(&tmp, OS_HEAP_AREA_BEGIN, 0x0, __ctru_heap_size,
                          MEMOP_ALLOC, MEMPERM_READ | MEMPERM_WRITE);
    if (R_FAILED(rc)) svcBreak(USERBREAK_PANIC);
    __ctru_heap = tmp;

    rc = svcControlMemory(&tmp, 0x0, 0x0, __ctru_linear_heap_size,
                          MEMOP_ALLOC_LINEAR, MEMPERM_READ | MEMPERM_WRITE);
    if (R_FAILED(rc)) svcBreak(USERBREAK_PANIC);
    __ctru_linear_heap = tmp;

    mappableInit(OS_MAP_AREA_BEGIN, OS_MAP_AREA_END);

    fake_heap_start = (char *)(uintptr_t)__ctru_heap;
    fake_heap_end   = fake_heap_start + __ctru_heap_size;
}

#define ALIGN_UP(x, a) (((u32)(x) + ((u32)(a) - 1u)) & ~((u32)(a) - 1u))
#define ARM_LDR_PC_MINUS_4 0xE51FF004u

static PalLoaderEnv g_env;

/* ============================================================================
 * Compact self-contained SHA-256 (FIPS 180-4) for .p2c integrity verification
 * ============================================================================ */

typedef struct {
    u32 state[8];
    u64 bitcount;
    u8  buf[64];
    u32 buflen;
} Sha256Ctx;

static const u32 kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline u32 rotr32(u32 x, u32 n) { return (x >> n) | (x << (32u - n)); }

static void sha256_transform(Sha256Ctx *ctx, const u8 block[64]) {
    u32 w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = ((u32)block[i * 4 + 0] << 24) |
               ((u32)block[i * 4 + 1] << 16) |
               ((u32)block[i * 4 + 2] << 8)  |
               ((u32)block[i * 4 + 3]);
    }
    for (int i = 16; i < 64; i++) {
        u32 s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    u32 a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    u32 e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        u32 S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        u32 ch = (e & f) ^ ((~e) & g);
        u32 t1 = h + S1 + ch + kSha256K[i] + w[i];
        u32 S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        u32 maj = (a & b) ^ (a & c) ^ (b & c);
        u32 t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(Sha256Ctx *ctx) {
    ctx->state[0] = 0x6a09e667u; ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u; ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu; ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu; ctx->state[7] = 0x5be0cd19u;
    ctx->bitcount = 0;
    ctx->buflen = 0;
}

static void sha256_update(Sha256Ctx *ctx, const u8 *data, size_t len) {
    ctx->bitcount += (u64)len * 8ULL;
    size_t i = 0;
    if (ctx->buflen > 0) {
        while (i < len && ctx->buflen < 64) {
            ctx->buf[ctx->buflen++] = data[i++];
        }
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->buflen = 0;
        }
    }
    while (i + 64 <= len) {
        sha256_transform(ctx, data + i);
        i += 64;
    }
    while (i < len) {
        ctx->buf[ctx->buflen++] = data[i++];
    }
}

static void sha256_final(Sha256Ctx *ctx, u8 out[32]) {
    ctx->buf[ctx->buflen++] = 0x80u;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) ctx->buf[ctx->buflen++] = 0;
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) ctx->buf[ctx->buflen++] = 0;
    for (int i = 0; i < 8; i++) {
        ctx->buf[56 + i] = (u8)(ctx->bitcount >> (56 - i * 8));
    }
    sha256_transform(ctx, ctx->buf);
    for (int i = 0; i < 8; i++) {
        out[i * 4 + 0] = (u8)(ctx->state[i] >> 24);
        out[i * 4 + 1] = (u8)(ctx->state[i] >> 16);
        out[i * 4 + 2] = (u8)(ctx->state[i] >> 8);
        out[i * 4 + 3] = (u8)(ctx->state[i]);
    }
}

/* ============================================================================
 * Helpers
 * ============================================================================ */

static void set_err(char *buf, size_t cap, const char *fmt, ...) {
    if (!buf || cap == 0) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
}

static u32 resolve_api_import(const Ps1RunnerApi *api, u16 import_idx) {
    if (!api) return 0;
    switch (import_idx) {
#define PS1_ABI_IMPORT(idx, sym, field) case (idx): return (u32)(uintptr_t)(api->field);
#include "ps1_abi_imports.h"
#undef PS1_ABI_IMPORT
        default:
            return 0;
    }
}

u32 pal_loader_find_free_va(u32 min_va, u32 max_va, u32 size) {
    u32 cur = ALIGN_UP(min_va, 0x1000u);
    size = ALIGN_UP(size, 0x1000u);
    if (size == 0 || cur >= max_va) return 0;

    while (cur < max_va) {
        MemInfo mi;
        PageInfo pi;
        memset(&mi, 0, sizeof(mi));
        Result res = svcQueryMemory(&mi, &pi, cur);
        if (R_FAILED(res) || mi.size == 0) {
            return 0;
        }
        u32 region_end = mi.base_addr + mi.size;
        if (region_end <= cur) return 0; /* wrap guard */

        if (mi.state == MEMSTATE_FREE) {
            u32 avail_end = (region_end > max_va) ? max_va : region_end;
            if (avail_end >= cur && (avail_end - cur) >= size) {
                return cur;
            }
        }
        cur = ALIGN_UP(region_end, 0x1000u);
    }
    return 0;
}

/* ============================================================================
 * Environment init & cache sync
 * ============================================================================ */

int pal_loader_init(PalLoaderEnv *out_env) {
    if (g_env.initialized) {
        if (out_env) *out_env = g_env;
        return 0;
    }

    memset(&g_env, 0, sizeof(g_env));

    Result res = svcDuplicateHandle(&g_env.proc_handle, CUR_PROCESS_HANDLE);
    if (R_FAILED(res)) {
        g_env.proc_handle = CUR_PROCESS_HANDLE;
    }

    s64 luma_ver = 0;
    Result lres = svcGetSystemInfo(&luma_ver, 0x10000, 0);
    if (R_SUCCEEDED(lres) && luma_ver != 0) {
        g_env.is_luma    = true;
        g_env.luma_major = (u32)((luma_ver >> 24) & 0xFF);
        g_env.luma_minor = (u32)((luma_ver >> 16) & 0xFF);
        g_env.luma_rev   = (u32)((luma_ver >> 8)  & 0xFF);
    } else {
        g_env.is_luma = false;
    }

    g_env.runner_end_va = (u32)(uintptr_t)&__end__;
    g_env.next_code_va  = ALIGN_UP(g_env.runner_end_va, 0x100000u);
    g_env.app_mem_size  = osGetMemRegionSize(MEMREGION_APPLICATION);

    /* Probe 1 page to deterministically learn whether MEMOP_MAP into code region
     * succeeds on this device/emulator before relocating any .p2c payload. */
    u8 *probe = (u8 *)memalign(0x1000u, 0x1000u);
    if (probe) {
        memset(probe, 0, 0x1000u);
        u32 probe_va = pal_loader_find_free_va(g_env.next_code_va, 0x07E00000u, 0x1000u);
        if (probe_va != 0) {
            g_env.probe_map_res = svcControlProcessMemory(
                g_env.proc_handle, probe_va, (u32)(uintptr_t)probe, 0x1000u,
                MEMOP_MAP, MEMPERM_READ | MEMPERM_EXECUTE);
            /* Note: Citra leaves r0 untouched (= proc_handle != 0) on unimplemented SVCs!
             * Verify res == 0 AND svcQueryMemory confirms probe_va is no longer FREE. */
            if (g_env.probe_map_res == 0) {
                MemInfo mi;
                PageInfo pi;
                memset(&mi, 0, sizeof(mi));
                if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, probe_va)) && mi.state != MEMSTATE_FREE) {
                    g_env.can_map_alias = true;
                }
                svcControlProcessMemory(
                    g_env.proc_handle, probe_va, (u32)(uintptr_t)probe, 0x1000u,
                    MEMOP_UNMAP, 0);
            }
        } else {
            g_env.probe_map_res = (Result)-1;
        }

        g_env.probe_prot_res = svcControlProcessMemory(
            g_env.proc_handle, (u32)(uintptr_t)probe, 0, 0x1000u,
            MEMOP_PROT, MEMPERM_READ | MEMPERM_EXECUTE);
        if (g_env.probe_prot_res == 0) {
            svcControlProcessMemory(
                g_env.proc_handle, (u32)(uintptr_t)probe, 0, 0x1000u,
                MEMOP_PROT, MEMPERM_READ | MEMPERM_WRITE);
        }
        free(probe);
    }

    g_env.initialized = true;
    if (out_env) *out_env = g_env;
    return 0;
}

const PalLoaderEnv *pal_loader_get_env(void) {
    if (!g_env.initialized) {
        pal_loader_init(NULL);
    }
    return &g_env;
}

PalICacheMethod pal_loader_sync_caches(void *rw_addr, void *exec_addr, u32 size,
                                       PalICacheMethod preferred) {
    (void)exec_addr;
    if (!g_env.initialized) {
        pal_loader_init(NULL);
    }
    if (rw_addr && size > 0) {
        svcFlushProcessDataCache(g_env.proc_handle, (u32)(uintptr_t)rw_addr, size);
    }

    if (!g_env.is_luma) {
        /* Non-Luma (e.g. Citra/Azahar): skip Luma custom SVCs and svcBackdoor cleanly. */
        return PAL_ICACHE_NONE;
    }

    if (preferred == PAL_ICACHE_BACKDOOR) {
        svcBackdoor(pal_icache_backdoor_cb);
        return PAL_ICACHE_BACKDOOR;
    }

    /* Default on Luma3DS: SVC 0x94 (InvalidateEntireInstructionCache).
     * Never use SVC 0x93 (c7,c5,1 by MVA) on RX-only pages (ARM11 DFSR=0x804). */
    pal_svc_icache_invalidate_all();
    return PAL_ICACHE_LUMA_94;
}

/* ============================================================================
 * Stage 1: Verify, allocate, stream, relocate, bind imports
 * ============================================================================ */

static int read_exact_at(FILE *fp, u32 offset, void *dst, size_t len) {
    if (len == 0) return 0;
    if (fseek(fp, (long)offset, SEEK_SET) != 0) return -1;
    return (fread(dst, 1, len, fp) == len) ? 0 : -1;
}

int pal_loader_load_stage1(const char *path, const Ps1RunnerApi *api,
                           u32 expected_flag, PalLoadedModule *out_mod,
                           char *err_buf, size_t err_cap) {
    if (!path || !api || !out_mod) {
        set_err(err_buf, err_cap, "invalid arguments");
        return -1;
    }
    if (!g_env.initialized) {
        pal_loader_init(NULL);
    }

    memset(out_mod, 0, sizeof(*out_mod));
    snprintf(out_mod->file_path, sizeof(out_mod->file_path), "%s", path);

    FILE *fp = fopen(path, "rb");
    if (!fp) {
        set_err(err_buf, err_cap, "cannot open %s", path);
        return -2;
    }

    if (fread(&out_mod->header, 1, sizeof(P2cFileHeader), fp) != sizeof(P2cFileHeader)) {
        fclose(fp);
        set_err(err_buf, err_cap, "short header read");
        return -3;
    }

    const P2cFileHeader *h = &out_mod->header;
    if (h->magic != P2C_FILE_MAGIC) {
        fclose(fp);
        set_err(err_buf, err_cap, "bad magic 0x%08lX", (unsigned long)h->magic);
        return -4;
    }
    if (h->format_version != P2C_FORMAT_VERSION || h->header_size != sizeof(P2cFileHeader)) {
        fclose(fp);
        set_err(err_buf, err_cap, "unsupported format v%u (hdr %u)",
                (unsigned)h->format_version, (unsigned)h->header_size);
        return -5;
    }
    if (h->abi_major != PS1_ABI_MAJOR) {
        fclose(fp);
        set_err(err_buf, err_cap, "ABI major mismatch (payload=%u, runner=%u)",
                (unsigned)h->abi_major, (unsigned)PS1_ABI_MAJOR);
        return -6;
    }
    if (h->abi_minor > PS1_ABI_MINOR) {
        fclose(fp);
        set_err(err_buf, err_cap, "payload requires newer runner (abi_minor=%u > %u)",
                (unsigned)h->abi_minor, (unsigned)PS1_ABI_MINOR);
        return -7;
    }
    if (expected_flag != 0 && (h->flags & expected_flag) == 0) {
        fclose(fp);
        set_err(err_buf, err_cap, "unexpected module flags 0x%lX", (unsigned long)h->flags);
        return -8;
    }

    /* Streamed SHA-256 verification over [header_size .. total_file_size) */
    fseek(fp, 0, SEEK_END);
    long actual_size = ftell(fp);
    if (actual_size < (long)sizeof(P2cFileHeader) || (u32)actual_size != h->total_file_size) {
        fclose(fp);
        set_err(err_buf, err_cap, "file size mismatch (%ld vs %lu)",
                actual_size, (unsigned long)h->total_file_size);
        return -9;
    }
    if (fseek(fp, (long)sizeof(P2cFileHeader), SEEK_SET) != 0) {
        fclose(fp);
        set_err(err_buf, err_cap, "seek failed");
        return -10;
    }

    u8 *hash_buf = (u8 *)malloc(16384u);
    if (!hash_buf) {
        fclose(fp);
        set_err(err_buf, err_cap, "oom hash buf");
        return -11;
    }
    Sha256Ctx sha;
    sha256_init(&sha);
    u32 remaining = h->total_file_size - (u32)sizeof(P2cFileHeader);
    while (remaining > 0) {
        size_t chunk = (remaining > 16384u) ? 16384u : (size_t)remaining;
        if (fread(hash_buf, 1, chunk, fp) != chunk) {
            free(hash_buf);
            fclose(fp);
            set_err(err_buf, err_cap, "read error during sha256");
            return -12;
        }
        sha256_update(&sha, hash_buf, chunk);
        remaining -= (u32)chunk;
    }
    free(hash_buf);
    u8 digest[32];
    sha256_final(&sha, digest);
    if (memcmp(digest, h->sha256, 32) != 0) {
        fclose(fp);
        set_err(err_buf, err_cap, "SHA-256 mismatch");
        return -13;
    }

    /* Allocate page-aligned segments in heap */
    out_mod->text_aligned = ALIGN_UP(h->text_size > 0 ? h->text_size : 1u, 0x1000u);
    out_mod->ro_aligned   = ALIGN_UP(h->rodata_size > 0 ? h->rodata_size : 1u, 0x1000u);
    u32 rw_total = h->data_size + h->bss_size;
    out_mod->rw_aligned   = (rw_total > 0) ? ALIGN_UP(rw_total, 0x1000u) : 0x1000u;

    out_mod->text_rw = (u8 *)memalign(0x1000u, out_mod->text_aligned);
    out_mod->ro_rw   = (u8 *)memalign(0x1000u, out_mod->ro_aligned);
    out_mod->rw_buf  = (u8 *)memalign(0x1000u, out_mod->rw_aligned);
    if (!out_mod->text_rw || !out_mod->ro_rw || !out_mod->rw_buf) {
        fclose(fp);
        set_err(err_buf, err_cap, "oom allocating segments (t=%lu r=%lu rw=%lu)",
                (unsigned long)out_mod->text_aligned,
                (unsigned long)out_mod->ro_aligned,
                (unsigned long)out_mod->rw_aligned);
        return -14;
    }

    memset(out_mod->text_rw, 0, out_mod->text_aligned);
    memset(out_mod->ro_rw,   0, out_mod->ro_aligned);
    memset(out_mod->rw_buf,  0, out_mod->rw_aligned); /* zeros .bss */

    if (read_exact_at(fp, h->text_file_off, out_mod->text_rw, h->text_size) != 0 ||
        read_exact_at(fp, h->rodata_file_off, out_mod->ro_rw, h->rodata_size) != 0 ||
        read_exact_at(fp, h->data_file_off, out_mod->rw_buf, h->data_size) != 0) {
        fclose(fp);
        set_err(err_buf, err_cap, "failed streaming segments");
        return -15;
    }

    /* Choose final execution VAs */
    out_mod->rw_va = (u32)(uintptr_t)out_mod->rw_buf;
    if (g_env.can_map_alias) {
        u32 need = out_mod->text_aligned + out_mod->ro_aligned;
        u32 va = pal_loader_find_free_va(g_env.next_code_va, 0x07E00000u, need);
        if (va != 0) {
            out_mod->text_exec_va = va;
            out_mod->ro_exec_va   = va + out_mod->text_aligned;
            g_env.next_code_va    = ALIGN_UP(va + need, 0x10000u);
            out_mod->map_strategy = PAL_MAP_ALIAS_RX;
        }
    }
    if (out_mod->map_strategy == PAL_MAP_NONE) {
        out_mod->text_exec_va = (u32)(uintptr_t)out_mod->text_rw;
        out_mod->ro_exec_va   = (u32)(uintptr_t)out_mod->ro_rw;
        out_mod->map_strategy = PAL_MAP_PROT_INPLACE;
    }

    /* Apply segment relocations */
    u8 *seg_rw[3] = { out_mod->text_rw, out_mod->ro_rw, out_mod->rw_buf };
    u32 seg_va[3] = { out_mod->text_exec_va, out_mod->ro_exec_va, out_mod->rw_va };
    u32 seg_lim[3] = { out_mod->text_aligned, out_mod->ro_aligned, out_mod->rw_aligned };

    if (h->reloc_count > 0) {
        P2cRelocEntry *relocs = (P2cRelocEntry *)malloc(h->reloc_count * sizeof(P2cRelocEntry));
        if (!relocs) {
            fclose(fp);
            set_err(err_buf, err_cap, "oom reloc table");
            return -16;
        }
        if (read_exact_at(fp, h->reloc_file_off, relocs, h->reloc_count * sizeof(P2cRelocEntry)) != 0) {
            free(relocs);
            fclose(fp);
            set_err(err_buf, err_cap, "failed reading relocs");
            return -17;
        }
        for (u32 i = 0; i < h->reloc_count; i++) {
            u32 info = relocs[i].info;
            u32 off  = P2C_RELOC_OFF(info);
            u32 lseg = P2C_RELOC_LOC_SEG(info);
            u32 tseg = P2C_RELOC_TARGET_SEG(info);
            u32 kind = P2C_RELOC_KIND(info);
            if (lseg >= 3u || tseg >= 3u || off + 4u > seg_lim[lseg]) {
                free(relocs);
                fclose(fp);
                set_err(err_buf, err_cap, "bad reloc #%lu", (unsigned long)i);
                return -18;
            }
            u32 val;
            memcpy(&val, seg_rw[lseg] + off, 4);
            if (kind == P2C_RELOC_ABS32) {
                val += seg_va[tseg];
            } else if (kind == P2C_RELOC_REL32) {
                val += (seg_va[tseg] - seg_va[lseg]);
            } else if (kind == P2C_RELOC_PREL31) {
                u32 hi = val & 0x80000000u;
                s32 s31 = (s32)(val & 0x7FFFFFFFu);
                if (s31 & 0x40000000) s31 -= 0x80000000;
                s31 += (s32)(seg_va[tseg] - seg_va[lseg]);
                val = hi | ((u32)s31 & 0x7FFFFFFFu);
            }
            memcpy(seg_rw[lseg] + off, &val, 4);
            out_mod->relocs_applied++;
        }
        free(relocs);
    }

    /* Patch surviving import veneer stubs */
    if (h->stub_count > 0) {
        P2cStubEntry *stubs = (P2cStubEntry *)malloc(h->stub_count * sizeof(P2cStubEntry));
        if (!stubs) {
            fclose(fp);
            set_err(err_buf, err_cap, "oom stub table");
            return -19;
        }
        if (read_exact_at(fp, h->stub_file_off, stubs, h->stub_count * sizeof(P2cStubEntry)) != 0) {
            free(stubs);
            fclose(fp);
            set_err(err_buf, err_cap, "failed reading stubs");
            return -20;
        }
        for (u32 i = 0; i < h->stub_count; i++) {
            u32 off = stubs[i].stub_off;
            u16 idx = stubs[i].import_idx;
            u32 target = resolve_api_import(api, idx);
            if (off + 8u > out_mod->text_aligned || target == 0) {
                free(stubs);
                fclose(fp);
                set_err(err_buf, err_cap, "unresolved import idx %u at stub 0x%lX",
                        (unsigned)idx, (unsigned long)off);
                return -21;
            }
            memcpy(out_mod->text_rw + off + 4u, &target, 4);
            out_mod->stubs_patched++;
        }
        free(stubs);
    }

    /* Bind direct BL/B import call sites when within ARM +/-32 MB range */
    if (h->bind_count > 0) {
        P2cBindEntry *binds = (P2cBindEntry *)malloc(h->bind_count * sizeof(P2cBindEntry));
        if (!binds) {
            fclose(fp);
            set_err(err_buf, err_cap, "oom bind table");
            return -22;
        }
        if (read_exact_at(fp, h->bind_file_off, binds, h->bind_count * sizeof(P2cBindEntry)) != 0) {
            free(binds);
            fclose(fp);
            set_err(err_buf, err_cap, "failed reading binds");
            return -23;
        }
        for (u32 i = 0; i < h->bind_count; i++) {
            u32 off = binds[i].call_site_off;
            u16 idx = binds[i].import_idx;
            u32 target = resolve_api_import(api, idx);
            if (off + 4u > out_mod->text_aligned || target == 0) {
                free(binds);
                fclose(fp);
                set_err(err_buf, err_cap, "bad bind site 0x%lX idx %u",
                        (unsigned long)off, (unsigned)idx);
                return -24;
            }
            s32 pc_plus_8 = (s32)(out_mod->text_exec_va + off + 8u);
            s32 delta = (s32)target - pc_plus_8;
            if (delta >= -0x02000000 && delta <= 0x01FFFFFC && (delta & 3) == 0) {
                u32 ins;
                memcpy(&ins, out_mod->text_rw + off, 4);
                ins = (ins & 0xFF000000u) | (((u32)(delta >> 2)) & 0x00FFFFFFu);
                memcpy(out_mod->text_rw + off, &ins, 4);
                out_mod->binds_direct++;
            } else {
                out_mod->binds_veneer++;
            }
        }
        free(binds);
    }

    /* Retain symbol map & boot-EXE directory */
    if (h->sym_count > 0) {
        out_mod->syms = (P2cSymEntry *)malloc(h->sym_count * sizeof(P2cSymEntry));
        if (!out_mod->syms ||
            read_exact_at(fp, h->sym_file_off, out_mod->syms, h->sym_count * sizeof(P2cSymEntry)) != 0) {
            fclose(fp);
            set_err(err_buf, err_cap, "failed reading sym table");
            return -25;
        }
        out_mod->sym_count = h->sym_count;
    }

    if (h->exe_count > 0) {
        out_mod->exes = (P2cExeEntry *)malloc(h->exe_count * sizeof(P2cExeEntry));
        if (!out_mod->exes ||
            read_exact_at(fp, h->exe_table_file_off, out_mod->exes, h->exe_count * sizeof(P2cExeEntry)) != 0) {
            fclose(fp);
            set_err(err_buf, err_cap, "failed reading exe table");
            return -26;
        }
        out_mod->exe_count = h->exe_count;
    }

    fclose(fp);
    return 0;
}

/* ============================================================================
 * Symbol lookup & load-time function detour installation
 * ============================================================================ */

const P2cSymEntry *pal_loader_find_sym(const PalLoadedModule *mod, u32 ps1_pc) {
    if (!mod || !mod->syms || mod->sym_count == 0) return NULL;
    u32 lo = 0, hi = mod->sym_count;
    while (lo < hi) {
        u32 mid = lo + ((hi - lo) >> 1);
        u32 mid_pc = mod->syms[mid].ps1_pc;
        if (mid_pc == ps1_pc) return &mod->syms[mid];
        if (mid_pc < ps1_pc) lo = mid + 1u;
        else hi = mid;
    }
    return NULL;
}

static bool arm_is_ldr_pc_imm(u32 ins) {
    /* ARM LDR Rd, [PC, #+/-imm12]: bits 27:25=010, P=1, B=0, W=0, L=1, Rn=15 */
    return (ins & 0x0F7F0000u) == 0x051F0000u;
}

static bool arm_ins_uses_pc_unsafe(u32 ins) {
    if (arm_is_ldr_pc_imm(ins)) return false; /* Handled by literal-relocating trampoline */
    /* Reject B/BL/BLX-imm (bits 27:25 == 101) */
    if ((ins & 0x0E000000u) == 0x0A000000u) return true;
    /* Reject other LDR/STR with Rn == PC (15) */
    if ((ins & 0x0C0F0000u) == 0x040F0000u) return true;
    /* Reject data-processing with Rn == PC (15) */
    if ((ins & 0x0C000000u) == 0x00000000u) {
        u32 rn = (ins >> 16) & 0xFu;
        u32 rm = ins & 0xFu;
        bool imm = (ins & (1u << 25)) != 0;
        if (rn == 15u) return true;
        if (!imm && rm == 15u) return true;
    }
    return false;
}

static u32 arm_relocate_ldr_pc_for_tramp(const PalLoadedModule *game_mod,
                                         u32 func_text_off, u32 ins_idx,
                                         u32 ins, u32 *out_lit) {
    if (!arm_is_ldr_pc_imm(ins)) {
        *out_lit = 0;
        return ins;
    }
    u32 imm12 = ins & 0xFFFu;
    bool add  = (ins & (1u << 23)) != 0;
    u32 pc_val = func_text_off + ins_idx * 4u + 8u;
    u32 lit_off = add ? (pc_val + imm12) : (pc_val - imm12);
    if (lit_off + 4u <= game_mod->text_aligned) {
        memcpy(out_lit, game_mod->text_rw + lit_off, 4);
    } else {
        *out_lit = 0;
    }
    /* Rewrite to LDR Rd, [PC, #8]: at +0 PC=+8 -> +16 (lit0); at +4 PC=+12 -> +20 (lit1) */
    return (ins & 0xF000F000u) | 0x059F0008u;
}

int pal_loader_apply_detours(PalLoadedModule *game_mod,
                             const Ps1DetourDesc *detours, u32 detour_count,
                             char *err_buf, size_t err_cap) {
    if (!game_mod || game_mod->finalized) {
        set_err(err_buf, err_cap, "game module invalid or already finalized");
        return -1;
    }
    if (!detours || detour_count == 0) return 0;
    if (detour_count > 128u) {
        set_err(err_buf, err_cap, "too many detours (%lu > 128)", (unsigned long)detour_count);
        return -2;
    }

    /* Allocate 4 KB trampoline page (128 x 32-byte slots) */
    game_mod->tramp_rw = (u8 *)memalign(0x1000u, 0x1000u);
    if (!game_mod->tramp_rw) {
        set_err(err_buf, err_cap, "oom trampoline page");
        return -3;
    }
    memset(game_mod->tramp_rw, 0, 0x1000u);

    bool tramp_mapped = false;
    if (g_env.can_map_alias) {
        u32 va = pal_loader_find_free_va(g_env.next_code_va, 0x07E00000u, 0x1000u);
        if (va != 0) {
            game_mod->tramp_exec_va = va;
            g_env.next_code_va = ALIGN_UP(va + 0x1000u, 0x10000u);
            tramp_mapped = true;
        }
    }
    if (!tramp_mapped) {
        game_mod->tramp_exec_va = (u32)(uintptr_t)game_mod->tramp_rw;
    }

    for (u32 i = 0; i < detour_count; i++) {
        const Ps1DetourDesc *d = &detours[i];
        const P2cSymEntry *sym = pal_loader_find_sym(game_mod, d->target_ps1_pc);
        if (!sym) {
            set_err(err_buf, err_cap, "detour target 0x%08lX not found in sym map",
                    (unsigned long)d->target_ps1_pc);
            return -4;
        }
        if (sym->func_size < 8u || sym->text_off + 8u > game_mod->text_aligned) {
            set_err(err_buf, err_cap, "detour target 0x%08lX too small (%lu bytes)",
                    (unsigned long)d->target_ps1_pc, (unsigned long)sym->func_size);
            return -5;
        }
        u32 ins0, ins1;
        memcpy(&ins0, game_mod->text_rw + sym->text_off + 0u, 4);
        memcpy(&ins1, game_mod->text_rw + sym->text_off + 4u, 4);
        if (arm_ins_uses_pc_unsafe(ins0) || arm_ins_uses_pc_unsafe(ins1)) {
            set_err(err_buf, err_cap, "detour target 0x%08lX has unsupported PC prologue (0x%08lX, 0x%08lX)",
                    (unsigned long)d->target_ps1_pc, (unsigned long)ins0, (unsigned long)ins1);
            return -6;
        }

        /* Build 32-byte trampoline: ins0', ins1', ldr pc,[pc,#-4], orig+8, lit0, lit1 */
        u32 lit0 = 0, lit1 = 0;
        u32 t_ins0 = arm_relocate_ldr_pc_for_tramp(game_mod, sym->text_off, 0u, ins0, &lit0);
        u32 t_ins1 = arm_relocate_ldr_pc_for_tramp(game_mod, sym->text_off, 1u, ins1, &lit1);

        u32 slot_off = game_mod->tramp_used * 32u;
        u32 tramp_words[8] = {
            t_ins0,
            t_ins1,
            ARM_LDR_PC_MINUS_4,
            game_mod->text_exec_va + sym->text_off + 8u,
            lit0,
            lit1,
            0u,
            0u
        };
        memcpy(game_mod->tramp_rw + slot_off, tramp_words, sizeof(tramp_words));

        if (d->orig_fn_out) {
            *d->orig_fn_out = (Ps1RecompFunc)(uintptr_t)(game_mod->tramp_exec_va + slot_off);
        }

        /* Patch function prologue in game_mod->text_rw to jump to d->hook_fn */
        u32 patch_words[2] = {
            ARM_LDR_PC_MINUS_4,
            (u32)(uintptr_t)d->hook_fn
        };
        memcpy(game_mod->text_rw + sym->text_off, patch_words, sizeof(patch_words));

        game_mod->tramp_used++;
        game_mod->detours_applied++;
    }

    /* Flush D-cache on trampoline page BEFORE mapping RX */
    svcFlushProcessDataCache(g_env.proc_handle, (u32)(uintptr_t)game_mod->tramp_rw, 0x1000u);
    if (tramp_mapped) {
        Result r = svcControlProcessMemory(
            g_env.proc_handle, game_mod->tramp_exec_va, (u32)(uintptr_t)game_mod->tramp_rw,
            0x1000u, MEMOP_MAP, MEMPERM_READ | MEMPERM_EXECUTE);
        if (R_FAILED(r)) {
            set_err(err_buf, err_cap, "trampoline MEMOP_MAP failed: 0x%08lX", (unsigned long)r);
            return -7;
        }
    } else {
        Result r = svcControlProcessMemory(
            g_env.proc_handle, (u32)(uintptr_t)game_mod->tramp_rw, 0,
            0x1000u, MEMOP_PROT, MEMPERM_READ | MEMPERM_EXECUTE);
        if (R_FAILED(r) && g_env.is_luma) {
            set_err(err_buf, err_cap, "trampoline MEMOP_PROT failed: 0x%08lX", (unsigned long)r);
            return -8;
        }
    }
    pal_loader_sync_caches(NULL, (void *)(uintptr_t)game_mod->tramp_exec_va, 0x1000u,
                           PAL_ICACHE_LUMA_94);
    return 0;
}

/* ============================================================================
 * Stage 2: Finalize RX/RO permissions, sync caches, validate & call init(api)
 * ============================================================================ */

int pal_loader_finalize_rx(PalLoadedModule *mod, const Ps1RunnerApi *api,
                           char *err_buf, size_t err_cap) {
    if (!mod || !api || mod->finalized) {
        set_err(err_buf, err_cap, "invalid module state");
        return -1;
    }

    /* Clean L1 D-cache through the RW backing views BEFORE MEMOP_MAP locks them */
    svcFlushProcessDataCache(g_env.proc_handle, (u32)(uintptr_t)mod->text_rw, mod->text_aligned);
    svcFlushProcessDataCache(g_env.proc_handle, (u32)(uintptr_t)mod->ro_rw,   mod->ro_aligned);

    if (mod->map_strategy == PAL_MAP_ALIAS_RX) {
        Result rt = svcControlProcessMemory(
            g_env.proc_handle, mod->text_exec_va, (u32)(uintptr_t)mod->text_rw,
            mod->text_aligned, MEMOP_MAP, MEMPERM_READ | MEMPERM_EXECUTE);
        mod->last_svc_res = rt;
        if (R_FAILED(rt)) {
            set_err(err_buf, err_cap, "MEMOP_MAP text failed: 0x%08lX", (unsigned long)rt);
            return -2;
        }
        Result rr = svcControlProcessMemory(
            g_env.proc_handle, mod->ro_exec_va, (u32)(uintptr_t)mod->ro_rw,
            mod->ro_aligned, MEMOP_MAP, MEMPERM_READ);
        mod->last_svc_res = rr;
        if (R_FAILED(rr)) {
            set_err(err_buf, err_cap, "MEMOP_MAP rodata failed: 0x%08lX", (unsigned long)rr);
            return -3;
        }
    } else {
        Result rt = svcControlProcessMemory(
            g_env.proc_handle, (u32)(uintptr_t)mod->text_rw, 0,
            mod->text_aligned, MEMOP_PROT, MEMPERM_READ | MEMPERM_EXECUTE);
        mod->last_svc_res = rt;
        if (rt != 0) {
            if (g_env.is_luma) {
                set_err(err_buf, err_cap, "MEMOP_PROT text failed: 0x%08lX", (unsigned long)rt);
                return -4;
            }
            /* Citra/non-Luma fallback: ControlProcessMemory unimplemented; memory executes as RW */
            mod->map_strategy = PAL_MAP_EMU_RW;
        } else {
            svcControlProcessMemory(
                g_env.proc_handle, (u32)(uintptr_t)mod->ro_rw, 0,
                mod->ro_aligned, MEMOP_PROT, MEMPERM_READ);
        }
    }

    mod->icache_method = pal_loader_sync_caches(
        NULL, (void *)(uintptr_t)mod->text_exec_va, mod->text_aligned, PAL_ICACHE_LUMA_94);

    mod->module = (const Ps1GameModule *)(uintptr_t)(mod->ro_exec_va + mod->header.module_ro_off);
    if (mod->module->magic != PS1_MODULE_MAGIC) {
        set_err(err_buf, err_cap, "bad module magic 0x%08lX", (unsigned long)mod->module->magic);
        return -5;
    }
    if (mod->module->abi_major != PS1_ABI_MAJOR) {
        set_err(err_buf, err_cap, "module struct ABI major %u != %u",
                (unsigned)mod->module->abi_major, (unsigned)PS1_ABI_MAJOR);
        return -6;
    }

    mod->finalized = true;

    if (mod->module->init) {
        int rc = mod->module->init(api);
        if (rc != 0) {
            set_err(err_buf, err_cap, "module init() returned %d", rc);
            return -7;
        }
    }
    return 0;
}

int pal_loader_load_and_init(const char *path, const Ps1RunnerApi *api,
                             u32 expected_flag, PalLoadedModule *out_mod,
                             char *err_buf, size_t err_cap) {
    int rc = pal_loader_load_stage1(path, api, expected_flag, out_mod, err_buf, err_cap);
    if (rc != 0) return rc;
    return pal_loader_finalize_rx(out_mod, api, err_buf, err_cap);
}

/* ============================================================================
 * Unmapped boot-only PS-X EXE tail streamer
 * ============================================================================ */

int pal_loader_read_boot_exe(const PalLoadedModule *mod, u32 disc_num,
                             u8 *dst_buf, size_t dst_cap,
                             size_t *out_size, char *out_name, size_t name_cap) {
    if (!mod || !mod->exes || mod->exe_count == 0 || !dst_buf) return -1;

    const P2cExeEntry *entry = NULL;
    for (u32 i = 0; i < mod->exe_count; i++) {
        if (mod->exes[i].disc_num == disc_num) {
            entry = &mod->exes[i];
            break;
        }
    }
    if (!entry) entry = &mod->exes[0];
    if (entry->size > dst_cap) return -2;

    FILE *fp = fopen(mod->file_path, "rb");
    if (!fp) return -3;
    int rc = read_exact_at(fp, entry->file_off, dst_buf, entry->size);
    fclose(fp);
    if (rc != 0) return -4;

    if (out_size) *out_size = entry->size;
    if (out_name && name_cap > 0) {
        snprintf(out_name, name_cap, "%s", entry->exe_name);
    }
    return 0;
}
