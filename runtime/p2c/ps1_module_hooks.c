/*
 * Auto-linked module descriptor for BUILD_MODE=hooks (hooks.p2c).
 * Collects all weak ps1_game_hook_* overrides, PalConfig, vsync_poll_addrs,
 * and optional Ps1DetourDesc[] from the game's open-source game_hooks.c.
 */

#include "ps1_abi.h"
#include "p2c_format.h"

#ifndef P2C_GAME_ID
#define P2C_GAME_ID "ps1_game"
#endif
#ifndef P2C_BUILD_INFO
#define P2C_BUILD_INFO "psx2ctr-hooks"
#endif

/* Owned by hooks.p2c in case game_hooks.c uses PS1_INLINE_MEM */
u32 g_ps1_pad_poll_phys = 0u;

const Ps1RunnerApi *g_p2c_api = NULL;

extern const PalConfig *pal_get_config(void) __attribute__((weak));
extern const u32 ps1_game_vsync_poll_addrs[] __attribute__((weak));
extern const u32 ps1_game_vsync_poll_count __attribute__((weak));
extern const Ps1DetourDesc ps1_game_detours[] __attribute__((weak));
extern const u32 ps1_game_detour_count __attribute__((weak));

static const Ps1GameHooks s_hooks_table = {
    .struct_size            = sizeof(Ps1GameHooks),
    .get_exe_for_disc       = ps1_game_hook_get_exe_for_disc,
    .on_boot                = ps1_game_hook_on_boot,
    .before_indirect_call   = ps1_game_hook_before_indirect_call,
    .on_vblank              = ps1_game_hook_on_vblank,
    .on_cd_nop              = ps1_game_hook_on_cd_nop,
    .on_cd_int2             = ps1_game_hook_on_cd_int2,
    .pad_poll_addr          = ps1_game_hook_pad_poll_addr,
    .is_vsync_poll_addr     = ps1_game_hook_is_vsync_poll_addr,
    .update_pad             = ps1_game_hook_update_pad,
    .is_idle_thread         = ps1_game_hook_is_idle_thread,
    .is_audio_thread        = ps1_game_hook_is_audio_thread,
    .vblank_fallback_thread = ps1_game_hook_vblank_fallback_thread,
    .irq_cb_table_addr      = ps1_game_hook_irq_cb_table_addr,
    .ui_load_font           = ps1_game_hook_ui_load_font,
    .ui_measure_char        = ps1_game_hook_ui_measure_char,
    .ui_draw_char           = ps1_game_hook_ui_draw_char,
    .ui_free_font           = ps1_game_hook_ui_free_font,
    .ui_draw_frame          = ps1_game_hook_ui_draw_frame,
    .gpu_prim               = ps1_game_hook_gpu_prim,
    .stereo_disparity       = ps1_game_hook_stereo_disparity,
    .render_frame           = ps1_game_hook_render_frame,
};

static int hooks_init(const Ps1RunnerApi *api) {
    g_p2c_api = api;
    return 0;
}

__attribute__((section(".rodata.p2c_module"), used))
const Ps1GameModule ps1_game_module = {
    .magic                = PS1_MODULE_MAGIC,
    .abi_major            = PS1_ABI_MAJOR,
    .abi_minor            = PS1_ABI_MINOR,
    .struct_size          = sizeof(Ps1GameModule),
    .flags                = P2C_FLAG_HOOKS,
    .game_id              = P2C_GAME_ID,
    .build_info           = P2C_BUILD_INFO,
    .min_runner_version   = 0x00010000u,
    .heap_bytes_hint      = 0u,
    .init                 = hooks_init,
    .fini                 = NULL,
    .config               = NULL,
    .config_size          = sizeof(PalConfig),
    .recomp_lookup        = NULL,
    .overlay_registry     = NULL,
    .overlay_count        = 0u,
    .overlay_load_addr    = 0u,
    .pad_poll_phys        = &g_ps1_pad_poll_phys,
    .vsync_poll_addrs     = ps1_game_vsync_poll_addrs,
    .vsync_poll_count     = 0u,
    .hooks                = &s_hooks_table,
    .detours              = ps1_game_detours,
    .detour_count         = 0u,
    .get_config           = pal_get_config,
    .overlay_count_ptr    = NULL,
    .vsync_poll_count_ptr = &ps1_game_vsync_poll_count,
    .detour_count_ptr     = &ps1_game_detour_count,
};
