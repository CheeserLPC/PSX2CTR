/*
 * Single source of truth for Runner -> Payload import indices (ABI v1).
 *
 * Define PS1_ABI_IMPORT(idx, sym, field) before including this file.
 * Rules:
 *   - NEVER reorder or remove existing indices within PS1_ABI_MAJOR == 1.
 *   - New imports must be appended at the end with an ABI_MINOR bump.
 */

#ifndef PS1_ABI_IMPORT
#error "Define PS1_ABI_IMPORT(idx, sym, field) before including ps1_abi_imports.h"
#endif

/* Hot memory slow paths (direct-BL bound when within +/-32 MB) */
PS1_ABI_IMPORT(0,  ps1_r8,                       r8)
PS1_ABI_IMPORT(1,  ps1_r16,                      r16)
PS1_ABI_IMPORT(2,  ps1_r32,                      r32)
PS1_ABI_IMPORT(3,  ps1_w8,                       w8)
PS1_ABI_IMPORT(4,  ps1_w16,                      w16)
PS1_ABI_IMPORT(5,  ps1_w32,                      w32)

/* Hot control flow & BIOS */
PS1_ABI_IMPORT(6,  ps1_call_indirect,            call_indirect)
PS1_ABI_IMPORT(7,  ps1_overlay_dispatch,         overlay_dispatch)
PS1_ABI_IMPORT(8,  ps1_syscall,                  syscall)
PS1_ABI_IMPORT(9,  ps1_bios_a0,                  bios_a0)
PS1_ABI_IMPORT(10, ps1_bios_b0,                  bios_b0)
PS1_ABI_IMPORT(11, ps1_bios_c0,                  bios_c0)

/* Hot GTE */
PS1_ABI_IMPORT(12, ps1_gte_exec,                 gte_exec)
PS1_ABI_IMPORT(13, ps1_gte_mtc2_special,         gte_mtc2_special)
PS1_ABI_IMPORT(14, ps1_gte_mfc2_irgb,            gte_mfc2_irgb)

/* Runtime services for hooks */
PS1_ABI_IMPORT(15, ps1_pump_vblank,              pump_vblank)
PS1_ABI_IMPORT(16, ps1_cd_get_disc,              cd_get_disc)
PS1_ABI_IMPORT(17, ps1_cd_swap_disc,             cd_swap_disc)
PS1_ABI_IMPORT(18, ps1_overlay_activate_by_name, overlay_activate_by_name)
PS1_ABI_IMPORT(19, ps1_overlay_active_name,      overlay_active_name)
PS1_ABI_IMPORT(20, ps1_active_recomp_lookup,     recomp_lookup)

/* PAL services */
PS1_ABI_IMPORT(21, pal_3ds_log,                  log)
PS1_ABI_IMPORT(22, svcGetSystemTick,             get_system_tick)
PS1_ABI_IMPORT(23, pal_ui_put_px,                ui_put_px)
PS1_ABI_IMPORT(24, pal_ui_blend_px,              ui_blend_px)
PS1_ABI_IMPORT(25, pal_pad_read,                 pad_read)

/* Stateful libc (shared with runner's newlib heap and devoptab) */
PS1_ABI_IMPORT(26, p2c_imp_malloc,               malloc)
PS1_ABI_IMPORT(27, p2c_imp_calloc,               calloc)
PS1_ABI_IMPORT(28, p2c_imp_realloc,              realloc)
PS1_ABI_IMPORT(29, p2c_imp_free,                 free)
PS1_ABI_IMPORT(30, p2c_imp_fopen,                fopen)
PS1_ABI_IMPORT(31, p2c_imp_fclose,               fclose)
PS1_ABI_IMPORT(32, p2c_imp_fread,                fread)
PS1_ABI_IMPORT(33, p2c_imp_fwrite,               fwrite)
PS1_ABI_IMPORT(34, p2c_imp_fseek,                fseek)
PS1_ABI_IMPORT(35, p2c_imp_ftell,                ftell)
PS1_ABI_IMPORT(36, p2c_imp_vsnprintf,            vsnprintf)

/* Bottom-screen touch widgets (ABI v1.1) */
PS1_ABI_IMPORT(37, pal_ui_register_widget,       ui_register_widget)
PS1_ABI_IMPORT(38, pal_ui_redraw_widgets,        ui_redraw_widgets)

/* Stereoscopic 3D hardware slider (ABI v1.2) */
PS1_ABI_IMPORT(39, pal_get_3d_slider,            get_3d_slider)
