#ifndef PS1_ABI_H
#define PS1_ABI_H

#include "ps1_cpu.h"
#include "ps1_overlay.h"
#include "ps1_game_hooks.h"
#include "pal_config.h"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PS1_ABI_MAJOR     1u
#define PS1_ABI_MINOR     2u
#define PS1_MODULE_MAGIC  0x4D433250u /* "P2CM" */
#define PS1_ABI_IMPORT_COUNT 40u

/*
 * Runner -> Payload API table passed to module->init(api).
 * Append-only within PS1_ABI_MAJOR == 1; inspect struct_size before reading
 * fields added in higher minor versions.
 */
typedef struct Ps1RunnerApi {
    u32         struct_size;
    u16         abi_major;
    u16         abi_minor;
    u32         runner_version;    /* packed 0xMMmmpppp */
    const char *runner_build;      /* git describe string */

    /* Memory slow paths (indices 0..5) */
    u8   (*r8 )(Ps1Cpu *cpu, u32 addr);
    u16  (*r16)(Ps1Cpu *cpu, u32 addr);
    u32  (*r32)(Ps1Cpu *cpu, u32 addr);
    void (*w8 )(Ps1Cpu *cpu, u32 addr, u32 val);
    void (*w16)(Ps1Cpu *cpu, u32 addr, u32 val);
    void (*w32)(Ps1Cpu *cpu, u32 addr, u32 val);

    /* Control flow & BIOS (indices 6..11) */
    void (*call_indirect)(Ps1Cpu *cpu, u32 addr);
    void (*overlay_dispatch)(Ps1Cpu *cpu, u32 addr);
    void (*syscall)(Ps1Cpu *cpu, u32 code);
    void (*bios_a0)(Ps1Cpu *cpu);
    void (*bios_b0)(Ps1Cpu *cpu);
    void (*bios_c0)(Ps1Cpu *cpu);

    /* GTE (indices 12..14) */
    void (*gte_exec)(Ps1Cpu *cpu, u32 op);
    void (*gte_mtc2_special)(Ps1Cpu *cpu, u32 reg, u32 val);
    u32  (*gte_mfc2_irgb)(const Ps1Cpu *cpu);

    /* Runtime services for hooks (indices 15..20) */
    void (*pump_vblank)(Ps1Cpu *cpu);
    int  (*cd_get_disc)(void);
    int  (*cd_swap_disc)(int target_disc, int shell_open_polls);
    int  (*overlay_activate_by_name)(const char *name);
    const char *(*overlay_active_name)(void);
    Ps1RecompFunc (*recomp_lookup)(u32 addr);

    /* PAL services (indices 21..25) */
    void (*log)(const char *fmt, ...);
    u64  (*get_system_tick)(void);
    void (*ui_put_px)(u8 *fb, int x, int y, u8 r, u8 g, u8 b);
    void (*ui_blend_px)(u8 *fb, int x, int y, u8 r, u8 g, u8 b, u8 alpha);
    u16  (*pad_read)(int port);

    /* Stateful libc (indices 26..36) */
    void  *(*malloc)(size_t size);
    void  *(*calloc)(size_t nmemb, size_t size);
    void  *(*realloc)(void *ptr, size_t size);
    void   (*free)(void *ptr);
    void  *(*fopen)(const char *path, const char *mode);
    int    (*fclose)(void *fp);
    size_t (*fread)(void *ptr, size_t size, size_t nmemb, void *fp);
    size_t (*fwrite)(const void *ptr, size_t size, size_t nmemb, void *fp);
    int    (*fseek)(void *fp, long offset, int whence);
    long   (*ftell)(void *fp);
    int    (*vsnprintf)(char *buf, size_t size, const char *fmt, va_list ap);

    /* Bottom-screen touch widgets (ABI v1.1, indices 37..38) */
    int  (*ui_register_widget)(int x, int y, int w, int h,
                               void (*draw_cb)(u8 *fb, int x, int y, int w, int h, void *user_data),
                               void (*tap_cb)(int tx, int ty, void *user_data),
                               void *user_data);
    void (*ui_redraw_widgets)(void);

    /* Stereoscopic 3D hardware slider (ABI v1.2, index 39) */
    float (*get_3d_slider)(void);
} Ps1RunnerApi;

/*
 * Optional load-time function detour descriptor exported by hooks.p2c.
 * Before mapping game.p2c RX, the loader locates target_ps1_pc in game.p2c's
 * P2cSymEntry table, builds a 16-byte RX trampoline to execute the original
 * prologue + resume at +8, stores the trampoline pointer into *orig_fn_out
 * (if non-NULL), and patches the prologue of target_ps1_pc to jump to hook_fn.
 */
typedef struct Ps1DetourDesc {
    u32            target_ps1_pc;  /* Guest PS1 function address, e.g. 0x8001ED5C */
    Ps1RecompFunc  hook_fn;        /* Replacement/wrapper function in hooks.p2c */
    Ps1RecompFunc *orig_fn_out;    /* Optional slot in hooks .bss/.data for trampoline */
} Ps1DetourDesc;

/*
 * Game hook table (1:1 with ps1_game_hooks.h). NULL = hook absent.
 * Append-only within PS1_ABI_MAJOR == 1.
 */
typedef struct Ps1GameHooks {
    u32 struct_size;
    const Ps1ExeDesc *(*get_exe_for_disc)(int boot_disc);
    void (*on_boot)(Ps1Cpu *cpu, int boot_disc);
    void (*before_indirect_call)(Ps1Cpu *cpu, u32 target_addr);
    void (*on_vblank)(Ps1Cpu *cpu, u32 vblank_ticks);
    int  (*on_cd_nop)(Ps1Cpu *cpu, int cur_disc, int consecutive_nops, int *shell_open_polls_out);
    void (*on_cd_int2)(Ps1Cpu *cpu, u8 cmd);
    u32  (*pad_poll_addr)(void);
    int  (*is_vsync_poll_addr)(u32 phys_addr);
    void (*update_pad)(Ps1Cpu *cpu, int active_port, u16 buttons, u8 lx, u8 ly, u8 rx, u8 ry);
    int  (*is_idle_thread)(int thread_idx);
    int  (*is_audio_thread)(Ps1Cpu *cpu, int thread_idx);
    int  (*vblank_fallback_thread)(Ps1Cpu *cpu, int cur_thread);
    u32  (*irq_cb_table_addr)(void);
    int  (*ui_load_font)(const char *disc_path);
    int  (*ui_measure_char)(char ch);
    int  (*ui_draw_char)(u8 *fb, int x, int y, char ch, u8 r, u8 g, u8 b, int shadow);
    void (*ui_free_font)(void);
    int  (*ui_draw_frame)(u8 *fb);
    int  (*gpu_prim)(u32 cmd, const u32 *pkt, int len);
    void (*stereo_disparity)(u32 cmd, int nverts, const float *px, const float *py,
                             float *pz, int is_tex, u16 tpage, u16 clut);
    int  (*render_frame)(Ps1Cpu *cpu);
} Ps1GameHooks;

/*
 * Payload -> Runner module descriptor pinned in .rodata.p2c_module.
 * Used by both game.p2c and optional hooks.p2c.
 */
typedef struct Ps1GameModule {
    u32         magic;             /* PS1_MODULE_MAGIC */
    u16         abi_major;
    u16         abi_minor;
    u32         struct_size;       /* sizeof(Ps1GameModule) */
    u32         flags;             /* P2C_FLAG_GAME or P2C_FLAG_HOOKS */
    const char *game_id;           /* e.g. "spyro", "hello" */
    const char *build_info;        /* git describe / date */
    u32         min_runner_version;
    u32         heap_bytes_hint;

    int  (*init)(const Ps1RunnerApi *api);
    void (*fini)(void);

    const PalConfig *config;
    u32              config_size;

    /* Default (single-EXE) tables; multi-EXE via hooks->get_exe_for_disc */
    Ps1RecompFunc          (*recomp_lookup)(u32 addr);
    const Ps1OverlayEntry  *overlay_registry;
    u32                     overlay_count;
    u32                     overlay_load_addr;

    /* Hot data owned by payload so inline paths need zero indirection */
    u32       *pad_poll_phys;
    const u32 *vsync_poll_addrs;
    u32        vsync_poll_count;

    const Ps1GameHooks *hooks;

    /* Optional load-time function detours (typically exported by hooks.p2c) */
    const Ps1DetourDesc *detours;
    u32                  detour_count;

    /* Indirect accessors for extern-const counts & pal_get_config() */
    const PalConfig *(*get_config)(void);
    const u32       *overlay_count_ptr;
    const u32       *vsync_poll_count_ptr;
    const u32       *detour_count_ptr;
} Ps1GameModule;

#ifdef __cplusplus
}
#endif

#endif /* PS1_ABI_H */
