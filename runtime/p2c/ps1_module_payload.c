/*
 * Auto-linked module descriptor for BUILD_MODE=payload (game.p2c).
 * Exports Ps1GameModule in .rodata.p2c_module referencing lifted recomp/overlay tables.
 */

#include "ps1_abi.h"
#include "p2c_format.h"

#ifndef P2C_GAME_ID
#define P2C_GAME_ID "ps1_game"
#endif
#ifndef P2C_BUILD_INFO
#define P2C_BUILD_INFO "psx2ctr-payload"
#endif
#ifndef P2C_OVL_LOAD_ADDR
#define P2C_OVL_LOAD_ADDR 0u
#endif

/* Owned by game.p2c so PS1_INLINE_MEM ps1_r16 needs zero indirection */
u32 g_ps1_pad_poll_phys = 0u;

const Ps1RunnerApi *g_p2c_api = NULL;

extern Ps1RecompFunc ps1_recomp_lookup(uint32_t addr) __attribute__((weak));
extern const Ps1OverlayEntry ps1_overlay_registry[] __attribute__((weak));
extern const uint32_t ps1_overlay_registry_count __attribute__((weak));
extern const PalConfig *pal_get_config(void) __attribute__((weak));

static int payload_init(const Ps1RunnerApi *api) {
    g_p2c_api = api;
    return 0;
}

__attribute__((section(".rodata.p2c_module"), used))
const Ps1GameModule ps1_game_module = {
    .magic                = PS1_MODULE_MAGIC,
    .abi_major            = PS1_ABI_MAJOR,
    .abi_minor            = PS1_ABI_MINOR,
    .struct_size          = sizeof(Ps1GameModule),
    .flags                = P2C_FLAG_GAME,
    .game_id              = P2C_GAME_ID,
    .build_info           = P2C_BUILD_INFO,
    .min_runner_version   = 0x00010000u,
    .heap_bytes_hint      = 0u,
    .init                 = payload_init,
    .fini                 = NULL,
    .config               = NULL,
    .config_size          = sizeof(PalConfig),
    .recomp_lookup        = ps1_recomp_lookup,
    .overlay_registry     = ps1_overlay_registry,
    .overlay_count        = 0u,
    .overlay_load_addr    = P2C_OVL_LOAD_ADDR,
    .pad_poll_phys        = &g_ps1_pad_poll_phys,
    .vsync_poll_addrs     = NULL,
    .vsync_poll_count     = 0u,
    .hooks                = NULL,
    .detours              = NULL,
    .detour_count         = 0u,
    .get_config           = pal_get_config,
    .overlay_count_ptr    = &ps1_overlay_registry_count,
    .vsync_poll_count_ptr = NULL,
    .detour_count_ptr     = NULL,
};
