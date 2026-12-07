#ifndef PS1_HOOKS_INTERNAL_H
#define PS1_HOOKS_INTERNAL_H

#include "ps1_game_hooks.h"

#ifdef PS1_SPLIT_RUNNER
#include "ps1_abi.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

extern Ps1GameHooks g_ps1_active_hooks;

const PalConfig       *ps1_module_host_get_config(void);
Ps1RecompFunc          ps1_module_host_recomp_lookup(u32 addr);
const Ps1OverlayEntry *ps1_module_host_get_overlays(u32 *out_count, u32 *out_load_addr);
const u32             *ps1_module_host_get_vsync_poll_addrs(u32 *out_count);
void                   ps1_module_host_sync_pad_poll_phys(u32 phys);
int                    ps1_module_host_read_boot_exe(u32 disc_num, u8 *dst, size_t cap,
                                                     size_t *out_size, char *out_name,
                                                     size_t name_cap);
int                    ps1_module_host_load_game(const char *game_p2c_path,
                                                 const char *hooks_p2c_path,
                                                 char *err_buf, size_t err_cap);
void                   ps1_module_host_get_stats(u32 *out_dir_bl, u32 *out_ven,
                                                 u32 *out_detours, bool *out_has_hooks);

#ifdef __cplusplus
}
#endif

#define PS1_HOOK(name) (g_ps1_active_hooks.name)

#else /* BUILD_MODE=monolithic */

#define PS1_HOOK(name) (ps1_game_hook_##name)

#endif /* PS1_SPLIT_RUNNER */

#endif /* PS1_HOOKS_INTERNAL_H */
