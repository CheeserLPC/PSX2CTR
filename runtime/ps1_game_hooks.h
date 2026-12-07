#ifndef PS1_GAME_HOOKS_H
#define PS1_GAME_HOOKS_H

#include "ps1_cpu.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Optional per-game weak hooks. Implement any subset in a game repo's game_hooks.c. */

/* Multi-EXE descriptor for games with multiple PS-X executables (e.g. multi-disc). */
typedef struct {
    const char *exe_name;                /* e.g. "SLUS_000.00" */
    const u8   *emb_start;               /* Optional bin2s embedded EXE start */
    const u8   *emb_end;                 /* Optional bin2s embedded EXE end */
    Ps1RecompFunc (*recomp_lookup)(u32); /* Lifted function lookup table */
    const void *overlay_registry;        /* Optional const Ps1OverlayEntry* */
    const u32  *overlay_registry_count;  /* Optional pointer to entry count */
    u32         overlay_load_addr;       /* Default overlay load address (0 = from registry) */
} Ps1ExeDesc;

/* Optional multi-EXE selector: return EXE descriptor for boot_disc (1..4), or NULL for default single-EXE. */
const Ps1ExeDesc *ps1_game_hook_get_exe_for_disc(int boot_disc) __attribute__((weak));

/* Called once after PS-X EXE load and runtime init, before entering recompiled PC. */
void ps1_game_hook_on_boot(Ps1Cpu *cpu, int boot_disc) __attribute__((weak));

/* Called before indirect calls/jumps (e.g. for game-specific OT flush or dispatch hooks). */
void ps1_game_hook_before_indirect_call(Ps1Cpu *cpu, u32 target_addr) __attribute__((weak));

/* Called on each VBlank after generic BIOS VBlank events have been delivered. */
void ps1_game_hook_on_vblank(Ps1Cpu *cpu, u32 vblank_ticks) __attribute__((weak));

/* Called when a CdlNop command is issued; return target disc (1..4) to trigger auto-swap,
 * or 0 to leave disc unchanged. If non-zero, *shell_open_polls_out sets lid-open poll count. */
int  ps1_game_hook_on_cd_nop(Ps1Cpu *cpu, int cur_disc, int consecutive_nops,
                             int *shell_open_polls_out) __attribute__((weak));

/* Optional notification when a CD-ROM INT2 completion fires. */
void ps1_game_hook_on_cd_int2(Ps1Cpu *cpu, u8 cmd) __attribute__((weak));

/* Optional watched RAM addresses (physical, 0 = unused) that trigger VBlank/pad refresh on poll. */
u32  ps1_game_hook_pad_poll_addr(void) __attribute__((weak));
int  ps1_game_hook_is_vsync_poll_addr(u32 phys_addr) __attribute__((weak));

/* Optional custom pad buffer writer (for games not using standard BIOS InitPAD). */
void ps1_game_hook_update_pad(Ps1Cpu *cpu, int active_port, u16 buttons,
                              u8 lx, u8 ly, u8 rx, u8 ry) __attribute__((weak));

/* Optional custom thread kernel hooks (e.g. MGS1 MTS). */
int  ps1_game_hook_is_idle_thread(int thread_idx) __attribute__((weak));
int  ps1_game_hook_is_audio_thread(Ps1Cpu *cpu, int thread_idx) __attribute__((weak));
int  ps1_game_hook_vblank_fallback_thread(Ps1Cpu *cpu, int cur_thread) __attribute__((weak));

/* Optional override for PsyQ IRQ callback table address (0 = use auto-tracked B0:0x19 HookEntryInt). */
u32  ps1_game_hook_irq_cb_table_addr(void) __attribute__((weak));

/* Optional custom font provider for bottom-screen pal_ui.c (return 1 if glyph drawn). */
int  ps1_game_hook_ui_load_font(const char *disc_path) __attribute__((weak));
int  ps1_game_hook_ui_measure_char(char ch) __attribute__((weak));
int  ps1_game_hook_ui_draw_char(u8 *fb, int x, int y, char ch,
                                u8 r, u8 g, u8 b, int shadow) __attribute__((weak));
void ps1_game_hook_ui_free_font(void) __attribute__((weak));
/* Optional custom decorative outer frame/border for bottom-screen pal_ui.c (return 1 if drawn). */
int  ps1_game_hook_ui_draw_frame(u8 *fb) __attribute__((weak));

/* Optional GP0 primitive intercept in pal_gfx.c; return >0 word count consumed to skip default draw, 0 for default. */
int  ps1_game_hook_gpu_prim(u32 cmd, const u32 *pkt, int len) __attribute__((weak));

/* Optional per-polygon stereoscopic 3D disparity override in pal_gfx.c.
 * Called when stereo 3D is active; modify pz[0..nverts-1] (0.0f = screen plane). */
void ps1_game_hook_stereo_disparity(u32 cmd, int nverts, const float *px, const float *py,
                                    float *pz, int is_tex, u16 tpage, u16 clut) __attribute__((weak));

/* Optional 60Hz render-interpolation wrapper around a game's main RenderFrame() call.
 * Return 1 if the hook executed the render pass(es) itself, or 0 for the default call. */
int  ps1_game_hook_render_frame(Ps1Cpu *cpu) __attribute__((weak));

/* Optional data-ified VSync poll physical addresses (up to 4 checked inline in ps1_r32). */
extern const u32 ps1_game_vsync_poll_addrs[] __attribute__((weak));
extern const u32 ps1_game_vsync_poll_count __attribute__((weak));

#ifdef __cplusplus
}
#endif

#endif /* PS1_GAME_HOOKS_H */
