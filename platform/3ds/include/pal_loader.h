#ifndef PAL_LOADER_H
#define PAL_LOADER_H

#include <3ds/types.h>
#include <stdbool.h>
#include <stddef.h>
#include "p2c_format.h"
#include "ps1_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAL_ICACHE_NONE     = 0,  /* Non-Luma / Citra fallback (no-op) */
    PAL_ICACHE_LUMA_94  = 1,  /* Luma3DS custom SVC 0x94 (InvalidateEntireInstructionCache) */
    PAL_ICACHE_BACKDOOR = 2,  /* ARM11 svcBackdoor (0x7B) MCR p15 fallback */
} PalICacheMethod;

typedef enum {
    PAL_MAP_NONE        = 0,
    PAL_MAP_ALIAS_RX    = 1,  /* svcControlProcessMemory MEMOP_MAP into code region */
    PAL_MAP_PROT_INPLACE = 2, /* svcControlProcessMemory MEMOP_PROT in place on heap */
    PAL_MAP_EMU_RW      = 3,  /* Emulator fallback where MEMOP_PROT returned error */
} PalMapStrategy;

typedef struct {
    bool   initialized;
    Handle proc_handle;
    bool   is_luma;
    u32    luma_major;
    u32    luma_minor;
    u32    luma_rev;
    u32    runner_end_va;
    u32    next_code_va;
    u32    app_mem_size;
    bool   can_map_alias;
    Result probe_map_res;
    Result probe_prot_res;
} PalLoaderEnv;

typedef struct {
    char             file_path[256];
    P2cFileHeader    header;

    /* Heap RW backing buffers (never freed once mapped RX) */
    u8              *text_rw;
    u32              text_aligned;
    u8              *ro_rw;
    u32              ro_aligned;
    u8              *rw_buf;
    u32              rw_aligned;

    /* Final runtime virtual addresses */
    u32              text_exec_va;
    u32              ro_exec_va;
    u32              rw_va;

    /* Metadata retained in heap */
    P2cSymEntry     *syms;
    u32              sym_count;
    P2cExeEntry     *exes;
    u32              exe_count;

    /* Trampoline page if detours were installed on this module */
    u8              *tramp_rw;
    u32              tramp_exec_va;
    u32              tramp_used;

    /* Load statistics & status */
    PalMapStrategy   map_strategy;
    PalICacheMethod  icache_method;
    Result           last_svc_res;
    u32              relocs_applied;
    u32              stubs_patched;
    u32              binds_direct;
    u32              binds_veneer;
    u32              detours_applied;
    bool             finalized;

    const Ps1GameModule *module;
} PalLoadedModule;

/* Assembly SVC wrappers (pal_loader_svc.s) */
void pal_svc_icache_invalidate_all(void);
s32  pal_icache_backdoor_cb(void);

/* Initialize loader environment (duplicates process handle, detects Luma, probes RX). */
int  pal_loader_init(PalLoaderEnv *out_env);
const PalLoaderEnv *pal_loader_get_env(void);

/* Flush D-cache on rw_addr and invalidate I-cache (using requested or best method). */
PalICacheMethod pal_loader_sync_caches(void *rw_addr, void *exec_addr, u32 size,
                                       PalICacheMethod preferred);

/* Stage 1: read, verify SHA-256, allocate, relocate, bind imports; leaves text/ro writable. */
int  pal_loader_load_stage1(const char *path, const Ps1RunnerApi *api,
                            u32 expected_flag, PalLoadedModule *out_mod,
                            char *err_buf, size_t err_cap);

/* Optional step between Stage 1 and Finalize: install hooks.p2c detours into game.p2c RW view. */
int  pal_loader_apply_detours(PalLoadedModule *game_mod,
                              const Ps1DetourDesc *detours, u32 detour_count,
                              char *err_buf, size_t err_cap);

/* Stage 2: flush D-cache, map RX/RO (MEMOP_MAP or MEMOP_PROT), sync I-cache, call init(api). */
int  pal_loader_finalize_rx(PalLoadedModule *mod, const Ps1RunnerApi *api,
                            char *err_buf, size_t err_cap);

/* Convenience single-call load (Stage 1 + Finalize) for modules that don't need detours. */
int  pal_loader_load_and_init(const char *path, const Ps1RunnerApi *api,
                              u32 expected_flag, PalLoadedModule *out_mod,
                              char *err_buf, size_t err_cap);

/* Stream an unmapped boot-only PS-X EXE from game.p2c tail straight into dst_buf. */
int  pal_loader_read_boot_exe(const PalLoadedModule *mod, u32 disc_num,
                              u8 *dst_buf, size_t dst_cap,
                              size_t *out_size, char *out_name, size_t name_cap);

/* Lookup a lifted function offset in mod->syms by guest PS1 PC. Returns NULL if not found. */
const P2cSymEntry *pal_loader_find_sym(const PalLoadedModule *mod, u32 ps1_pc);

/* Find contiguous MEMSTATE_FREE virtual space starting at min_va up to max_va. */
u32  pal_loader_find_free_va(u32 min_va, u32 max_va, u32 size);

#ifdef __cplusplus
}
#endif

#endif /* PAL_LOADER_H */
