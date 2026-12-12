/*
 * Runner-side host bridge for BUILD_MODE=runner (PS1_SPLIT_RUNNER).
 * Owns the Ps1RunnerApi table, loads game.p2c + optional hooks.p2c via pal_loader,
 * and exposes merged PalConfig / Ps1GameHooks / overlays / vsync_poll_addrs / boot EXE.
 */

#ifdef PS1_SPLIT_RUNNER

#include "ps1_hooks_internal.h"
#include "ps1_mem.h"
#include "ps1_overlay.h"
#include "ps1_pal_shim.h"
#include "pal_loader.h"

#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern Ps1RecompFunc ps1_active_recomp_lookup(uint32_t addr);
extern void pal_ui_put_px(u8 *fb, int x, int y, u8 r, u8 g, u8 b);
extern void pal_ui_blend_px(u8 *fb, int x, int y, u8 r, u8 g, u8 b, u8 alpha);
extern int  pal_ui_register_widget(int x, int y, int w, int h,
                                   void (*draw_cb)(u8 *fb, int x, int y, int w, int h, void *user_data),
                                   void (*tap_cb)(int tx, int ty, void *user_data),
                                   void *user_data);
extern void pal_ui_redraw_widgets(void);

Ps1GameHooks g_ps1_active_hooks;

static PalLoadedModule g_game_mod;
static PalLoadedModule g_hooks_mod;
static bool            g_has_game  = false;
static bool            g_has_hooks = false;
static Ps1RunnerApi    g_runner_api;
static const PalConfig *g_active_cfg = NULL;
static const u32       *g_vsync_addrs = NULL;
static u32              g_vsync_count = 0;

/* Stateful libc wrappers matching Ps1RunnerApi's void* FILE handles */
static void  *host_fopen(const char *path, const char *mode) { return (void *)fopen(path, mode); }
static int    host_fclose(void *fp) { return fclose((FILE *)fp); }
static size_t host_fread(void *ptr, size_t size, size_t nmemb, void *fp) {
    return fread(ptr, size, nmemb, (FILE *)fp);
}
static size_t host_fwrite(const void *ptr, size_t size, size_t nmemb, void *fp) {
    return fwrite(ptr, size, nmemb, (FILE *)fp);
}
static int    host_fseek(void *fp, long offset, int whence) {
    return fseek((FILE *)fp, offset, whence);
}
static long   host_ftell(void *fp) { return ftell((FILE *)fp); }
static u64    host_get_system_tick(void) { return svcGetSystemTick(); }

static void init_runner_api(void) {
    memset(&g_runner_api, 0, sizeof(g_runner_api));
    g_runner_api.struct_size              = sizeof(Ps1RunnerApi);
    g_runner_api.abi_major                = PS1_ABI_MAJOR;
    g_runner_api.abi_minor                = PS1_ABI_MINOR;
    g_runner_api.runner_version           = 0x00010000u;
    g_runner_api.runner_build             = "psx2ctr-runner-2b";

    g_runner_api.r8                       = ps1_r8;
    g_runner_api.r16                      = ps1_r16;
    g_runner_api.r32                      = ps1_r32;
    g_runner_api.w8                       = ps1_w8;
    g_runner_api.w16                      = ps1_w16;
    g_runner_api.w32                      = ps1_w32;

    g_runner_api.call_indirect            = ps1_call_indirect;
    g_runner_api.overlay_dispatch         = ps1_overlay_dispatch;
    g_runner_api.syscall                  = ps1_syscall;
    g_runner_api.bios_a0                  = ps1_bios_a0;
    g_runner_api.bios_b0                  = ps1_bios_b0;
    g_runner_api.bios_c0                  = ps1_bios_c0;

    g_runner_api.gte_exec                 = ps1_gte_exec;
    g_runner_api.gte_mtc2_special         = ps1_gte_mtc2_special;
    g_runner_api.gte_mfc2_irgb            = ps1_gte_mfc2_irgb;

    g_runner_api.pump_vblank              = ps1_pump_vblank;
    g_runner_api.cd_get_disc              = ps1_cd_get_disc;
    g_runner_api.cd_swap_disc             = ps1_cd_swap_disc;
    g_runner_api.overlay_activate_by_name = ps1_overlay_activate_by_name;
    g_runner_api.overlay_active_name      = ps1_overlay_active_name;
    g_runner_api.recomp_lookup            = ps1_active_recomp_lookup;

    g_runner_api.log                      = pal_3ds_log;
    g_runner_api.get_system_tick          = host_get_system_tick;
    g_runner_api.ui_put_px                = pal_ui_put_px;
    g_runner_api.ui_blend_px              = pal_ui_blend_px;
    g_runner_api.pad_read                 = pal_pad_read;

    g_runner_api.malloc                   = malloc;
    g_runner_api.calloc                   = calloc;
    g_runner_api.realloc                  = realloc;
    g_runner_api.free                     = free;
    g_runner_api.fopen                    = host_fopen;
    g_runner_api.fclose                   = host_fclose;
    g_runner_api.fread                    = host_fread;
    g_runner_api.fwrite                   = host_fwrite;
    g_runner_api.fseek                    = host_fseek;
    g_runner_api.ftell                    = host_ftell;
    g_runner_api.vsnprintf                = vsnprintf;
    g_runner_api.ui_register_widget       = pal_ui_register_widget;
    g_runner_api.ui_redraw_widgets        = pal_ui_redraw_widgets;
    g_runner_api.get_3d_slider            = pal_get_3d_slider;
}

static void merge_hooks(Ps1GameHooks *dst, const Ps1GameHooks *src) {
    if (!dst || !src) return;
    /* Copy only fields present in src->struct_size, preserving non-NULL overrides */
    u32 sz = src->struct_size;
    if (sz == 0 || sz > sizeof(Ps1GameHooks)) sz = sizeof(Ps1GameHooks);
    /* Since every field after struct_size is a function pointer, overlay non-NULL entries */
    size_t nptrs = (sz - offsetof(Ps1GameHooks, get_exe_for_disc)) / sizeof(void *);
    void **d = (void **)&dst->get_exe_for_disc;
    void *const *s = (void *const *)&src->get_exe_for_disc;
    for (size_t i = 0; i < nptrs; i++) {
        if (s[i] != NULL) {
            d[i] = s[i];
        }
    }
    dst->struct_size = sizeof(Ps1GameHooks);
}

static u32 mod_get_detour_count(const Ps1GameModule *m) {
    if (!m) return 0u;
    if (m->struct_size >= offsetof(Ps1GameModule, detour_count_ptr) + sizeof(m->detour_count_ptr) &&
        m->detour_count_ptr) {
        return *m->detour_count_ptr;
    }
    return m->detour_count;
}

static u32 mod_get_vsync_count(const Ps1GameModule *m) {
    if (!m) return 0u;
    if (m->struct_size >= offsetof(Ps1GameModule, vsync_poll_count_ptr) + sizeof(m->vsync_poll_count_ptr) &&
        m->vsync_poll_count_ptr) {
        return *m->vsync_poll_count_ptr;
    }
    return m->vsync_poll_count;
}

static u32 mod_get_overlay_count(const Ps1GameModule *m) {
    if (!m) return 0u;
    if (m->struct_size >= offsetof(Ps1GameModule, overlay_count_ptr) + sizeof(m->overlay_count_ptr) &&
        m->overlay_count_ptr) {
        return *m->overlay_count_ptr;
    }
    return m->overlay_count;
}

static const PalConfig *mod_get_config(const Ps1GameModule *m) {
    if (!m) return NULL;
    if (m->struct_size >= offsetof(Ps1GameModule, get_config) + sizeof(m->get_config) &&
        m->get_config) {
        const PalConfig *c = m->get_config();
        if (c) return c;
    }
    return m->config;
}

int ps1_module_host_load_game(const char *game_p2c_path,
                              const char *hooks_p2c_path,
                              char *err_buf, size_t err_cap) {
    init_runner_api();
    pal_loader_init(NULL);

    memset(&g_ps1_active_hooks, 0, sizeof(g_ps1_active_hooks));
    g_ps1_active_hooks.struct_size = sizeof(Ps1GameHooks);
    g_has_game  = false;
    g_has_hooks = false;
    g_active_cfg = NULL;
    g_vsync_addrs = NULL;
    g_vsync_count = 0;

    u64 t0 = svcGetSystemTick();

    /* 1. Stage 1 load game.p2c (leaves text RW for optional hooks.p2c detours) */
    int rc = pal_loader_load_stage1(game_p2c_path, &g_runner_api, P2C_FLAG_GAME,
                                    &g_game_mod, err_buf, err_cap);
    if (rc != 0) return rc;

    /* 2. If hooks.p2c exists, load & finalize it, then install its detours into game.p2c */
    if (hooks_p2c_path && hooks_p2c_path[0]) {
        FILE *probe = fopen(hooks_p2c_path, "rb");
        if (probe) {
            fclose(probe);
            rc = pal_loader_load_and_init(hooks_p2c_path, &g_runner_api, P2C_FLAG_HOOKS,
                                          &g_hooks_mod, err_buf, err_cap);
            if (rc != 0) return rc;
            g_has_hooks = true;

            u32 det_cnt = mod_get_detour_count(g_hooks_mod.module);
            if (g_hooks_mod.module && g_hooks_mod.module->detours && det_cnt > 0) {
                rc = pal_loader_apply_detours(&g_game_mod,
                                              g_hooks_mod.module->detours,
                                              det_cnt,
                                              err_buf, err_cap);
                if (rc != 0) return rc;
            }
        }
    }

    /* 3. Finalize game.p2c RX + sync caches + call game init() */
    rc = pal_loader_finalize_rx(&g_game_mod, &g_runner_api, err_buf, err_cap);
    if (rc != 0) return rc;
    g_has_game = true;

    /* 4. Merge active PalConfig, Ps1GameHooks, and vsync_poll_addrs (hooks.p2c overrides game.p2c) */
    if (g_game_mod.module) {
        const PalConfig *gc = mod_get_config(g_game_mod.module);
        if (gc) g_active_cfg = gc;
        if (g_game_mod.module->hooks) merge_hooks(&g_ps1_active_hooks, g_game_mod.module->hooks);
        u32 vc = mod_get_vsync_count(g_game_mod.module);
        if (g_game_mod.module->vsync_poll_addrs && vc > 0) {
            g_vsync_addrs = g_game_mod.module->vsync_poll_addrs;
            g_vsync_count = vc;
        }
    }
    if (g_has_hooks && g_hooks_mod.module) {
        const PalConfig *hc = mod_get_config(g_hooks_mod.module);
        if (hc) g_active_cfg = hc;
        if (g_hooks_mod.module->hooks) merge_hooks(&g_ps1_active_hooks, g_hooks_mod.module->hooks);
        u32 vc = mod_get_vsync_count(g_hooks_mod.module);
        if (g_hooks_mod.module->vsync_poll_addrs && vc > 0) {
            g_vsync_addrs = g_hooks_mod.module->vsync_poll_addrs;
            g_vsync_count = vc;
        }
    }

    u64 dt_ms = ((svcGetSystemTick() - t0) * 1000ULL) / (u64)SYSCLOCK_ARM11;
    pal_3ds_log("[LOADER] Loaded %s in %llums (va=0x%08lX rel=%lu stub=%lu dirBL=%lu ven=%lu det=%lu hooks=%d)\n",
                g_game_mod.header.game_id,
                (unsigned long long)dt_ms,
                (unsigned long)g_game_mod.text_exec_va,
                (unsigned long)g_game_mod.relocs_applied,
                (unsigned long)g_game_mod.stubs_patched,
                (unsigned long)g_game_mod.binds_direct,
                (unsigned long)g_game_mod.binds_veneer,
                (unsigned long)g_game_mod.detours_applied,
                g_has_hooks ? 1 : 0);
    return 0;
}

const PalConfig *ps1_module_host_get_config(void) {
    return g_active_cfg;
}

Ps1RecompFunc ps1_module_host_recomp_lookup(u32 addr) {
    if (g_has_game && g_game_mod.module && g_game_mod.module->recomp_lookup) {
        return g_game_mod.module->recomp_lookup(addr);
    }
    return NULL;
}

const Ps1OverlayEntry *ps1_module_host_get_overlays(u32 *out_count, u32 *out_load_addr) {
    if (g_has_game && g_game_mod.module && g_game_mod.module->overlay_registry) {
        if (out_count)     *out_count     = mod_get_overlay_count(g_game_mod.module);
        if (out_load_addr) *out_load_addr = g_game_mod.module->overlay_load_addr;
        return g_game_mod.module->overlay_registry;
    }
    if (out_count)     *out_count     = 0;
    if (out_load_addr) *out_load_addr = 0;
    return NULL;
}

const u32 *ps1_module_host_get_vsync_poll_addrs(u32 *out_count) {
    if (out_count) *out_count = g_vsync_count;
    return g_vsync_addrs;
}

void ps1_module_host_sync_pad_poll_phys(u32 phys) {
    if (g_has_game && g_game_mod.module && g_game_mod.module->pad_poll_phys) {
        *g_game_mod.module->pad_poll_phys = phys;
    }
    if (g_has_hooks && g_hooks_mod.module && g_hooks_mod.module->pad_poll_phys) {
        *g_hooks_mod.module->pad_poll_phys = phys;
    }
}

int ps1_module_host_read_boot_exe(u32 disc_num, u8 *dst, size_t cap,
                                  size_t *out_size, char *out_name, size_t name_cap) {
    if (!g_has_game) return -1;
    return pal_loader_read_boot_exe(&g_game_mod, disc_num, dst, cap,
                                    out_size, out_name, name_cap);
}

void ps1_module_host_get_stats(u32 *out_dir_bl, u32 *out_ven,
                               u32 *out_detours, bool *out_has_hooks) {
    if (out_dir_bl)    *out_dir_bl    = g_game_mod.binds_direct;
    if (out_ven)       *out_ven       = g_game_mod.binds_veneer;
    if (out_detours)   *out_detours   = g_game_mod.detours_applied;
    if (out_has_hooks) *out_has_hooks = g_has_hooks;
}

#endif /* PS1_SPLIT_RUNNER */
