#include "ps1_mem.h"
#include "ps1_overlay.h"
#include "ps1_pal_shim.h"
#include "ps1_hooks_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Default single-EXE lifted dispatch lookup (weak so multi-EXE games can override via Ps1ExeDesc) */
extern Ps1RecompFunc ps1_recomp_lookup(uint32_t addr) __attribute__((weak));

/* Optional default embedded PS-X EXE symbols (bin2s) */
extern const u8 ps1_boot_exe[] __attribute__((weak));
extern const u8 ps1_boot_exe_end[] __attribute__((weak));

static const Ps1ExeDesc *g_active_exe = NULL;

Ps1RecompFunc ps1_active_recomp_lookup(uint32_t addr) {
    if (g_active_exe && g_active_exe->recomp_lookup) {
        return g_active_exe->recomp_lookup(addr);
    }
#ifdef PS1_SPLIT_RUNNER
    {
        Ps1RecompFunc fn = ps1_module_host_recomp_lookup(addr);
        if (fn) return fn;
    }
#endif
    if (ps1_recomp_lookup) {
        return ps1_recomp_lookup(addr);
    }
    return (Ps1RecompFunc)0;
}

static Ps1DispatchFn g_dispatch_fn = NULL;

void ps1_set_dispatch_fn(Ps1DispatchFn fn) {
    g_dispatch_fn = fn;
}

void ps1_recomp_dispatch(Ps1Cpu *cpu, u32 addr) {
    if (g_dispatch_fn && g_dispatch_fn != ps1_recomp_dispatch) {
        g_dispatch_fn(cpu, addr);
        return;
    }
    Ps1RecompFunc fn = ps1_active_recomp_lookup(addr);
    if (fn) {
        fn(cpu);
        return;
    }
    pal_3ds_log("ps1_recomp_dispatch: unmapped indirect call 0x%08X (ra=0x%08X)\n",
                 addr, cpu->r[31]);
}

void ps1_recomp_entry(Ps1Cpu *cpu) {
    Ps1RecompFunc fn = ps1_active_recomp_lookup(cpu->pc);
    if (fn) {
        fn(cpu);
    } else {
        pal_3ds_log("ps1_recomp_entry: no lifted function at PC=0x%08X\n", cpu->pc);
    }
}

void ps1_call_indirect(Ps1Cpu *cpu, u32 addr) {
    if (PS1_HOOK(before_indirect_call)) {
        PS1_HOOK(before_indirect_call)(cpu, addr);
    }
    u32 phys = addr & 0x1FFFFFFFu;
    if (phys == 0x000000A0u) {
        ps1_bios_a0(cpu);
        return;
    }
    if (phys == 0x000000B0u) {
        ps1_bios_b0(cpu);
        return;
    }
    if (phys == 0x000000C0u) {
        ps1_bios_c0(cpu);
        return;
    }
    if (phys >= 0x0000C000u && phys < 0x0000C080u) {
        cpu->r[9] = (phys - 0x0000C000u) >> 2;
        ps1_bios_c0(cpu);
        return;
    }
    if (g_dispatch_fn) {
        g_dispatch_fn(cpu, addr);
        return;
    }
    ps1_recomp_dispatch(cpu, addr);
}

static int load_psx_exe_bytes(Ps1Cpu *cpu, const u8 *buf, size_t len) {
    if (len < 2048u || memcmp(buf, "PS-X EXE", 8) != 0) {
        return -1;
    }
    u32 init_pc, init_gp, dst_addr, text_size, sp_base, sp_off;
    memcpy(&init_pc,   buf + 0x10, 4);
    memcpy(&init_gp,   buf + 0x14, 4);
    memcpy(&dst_addr,  buf + 0x18, 4);
    memcpy(&text_size, buf + 0x1C, 4);
    memcpy(&sp_base,   buf + 0x30, 4);
    memcpy(&sp_off,    buf + 0x34, 4);

    u32 phys = dst_addr & PS1_RAM_MASK;
    size_t avail = len - 2048u;
    if (text_size > avail) text_size = (u32)avail;
    if (phys + text_size > PS1_RAM_SIZE) {
        text_size = PS1_RAM_SIZE - phys;
    }
    memcpy(cpu->ram + phys, buf + 2048u, text_size);

    cpu->pc = init_pc;
    cpu->r[28] = init_gp;
    u32 sp = sp_base + sp_off;
    if (sp == 0u) sp = 0x801FFF00u;
    cpu->r[29] = sp;
    cpu->r[30] = sp;
    cpu->r[31] = 0x80000000u;
    return 0;
}

static int load_boot_exe(Ps1Cpu *cpu, int boot_disc) {
#ifdef PS1_SPLIT_RUNNER
    {
        /* Stream boot-only PS-X EXE directly from unmapped tail of game.p2c (0 permanent FCRAM) */
        size_t cap = PS1_RAM_SIZE + 4096u;
        u8 *tmp = (u8 *)malloc(cap);
        if (tmp) {
            size_t sz = 0;
            char tail_name[32] = { 0 };
            if (ps1_module_host_read_boot_exe((u32)(boot_disc > 0 ? boot_disc : 1),
                                              tmp, cap, &sz, tail_name, sizeof(tail_name)) == 0) {
                int rc = load_psx_exe_bytes(cpu, tmp, sz);
                free(tmp);
                if (rc == 0) {
                    pal_3ds_log("Loaded boot-tail %s from game.p2c (%u bytes)\n",
                                tail_name[0] ? tail_name : "PS-X EXE", (unsigned)sz);
                    return 0;
                }
            } else {
                free(tmp);
            }
        }
    }
#else
    (void)boot_disc;
#endif
    const u8 *emb_start = (g_active_exe && g_active_exe->emb_start) ? g_active_exe->emb_start : &ps1_boot_exe[0];
    const u8 *emb_end   = (g_active_exe && g_active_exe->emb_end)   ? g_active_exe->emb_end   : &ps1_boot_exe_end[0];
    const char *exe_name = (g_active_exe && g_active_exe->exe_name) ? g_active_exe->exe_name : NULL;

    if (emb_start && emb_end && emb_end > emb_start) {
        size_t sz = (size_t)(emb_end - emb_start);
        if (load_psx_exe_bytes(cpu, emb_start, sz) == 0) {
            pal_3ds_log("Loaded embedded %s (%u bytes)\n", exe_name ? exe_name : "PS-X EXE", (unsigned)sz);
            return 0;
        }
    }

    if (!exe_name || !exe_name[0]) {
        return -1;
    }

    const char *sdmc_dir = "sdmc:/ps1";
#ifdef PS1_HAVE_PAL_CONFIG
    const PalConfig *cfg = pal_get_config();
    if (cfg && cfg->sdmc_dir && cfg->sdmc_dir[0] != '\0') {
        sdmc_dir = cfg->sdmc_dir;
    }
#endif

    char path_romfs[128];
    char path_sdmc_dir[128];
    char path_sdmc_root[128];
    snprintf(path_romfs, sizeof(path_romfs), "romfs:/%s", exe_name);
    snprintf(path_sdmc_dir, sizeof(path_sdmc_dir), "%s/%s", sdmc_dir, exe_name);
    snprintf(path_sdmc_root, sizeof(path_sdmc_root), "sdmc:/%s", exe_name);

    const char *const paths[4] = {
        path_romfs,
        path_sdmc_dir,
        path_sdmc_root,
        exe_name,
    };

    for (size_t i = 0; i < 4u; i++) {
        FILE *f = fopen(paths[i], "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END);
        long fsz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (fsz > 2048 && fsz <= (long)(PS1_RAM_SIZE + 4096u)) {
            u8 *tmp = (u8 *)malloc((size_t)fsz);
            if (tmp) {
                size_t rd = fread(tmp, 1, (size_t)fsz, f);
                int rc = load_psx_exe_bytes(cpu, tmp, rd);
                free(tmp);
                if (rc == 0) {
                    fclose(f);
                    pal_3ds_log("Loaded %s (%ld bytes)\n", paths[i], fsz);
                    return 0;
                }
            }
        }
        fclose(f);
    }
    return -1;
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    Ps1Cpu cpu;
    memset(&cpu, 0, sizeof(cpu));

    cpu.ram = (u8 *)calloc(1, PS1_RAM_SIZE);
    cpu.scratch = (u8 *)calloc(1, PS1_SCRATCH_SIZE);
    if (!cpu.ram || !cpu.scratch) {
        pal_3ds_log("Failed to allocate PS1 RAM/scratchpad\n");
        free(cpu.ram);
        free(cpu.scratch);
        return -1;
    }

    int boot_disc = ps1_cd_get_disc();
    g_active_exe = PS1_HOOK(get_exe_for_disc) ? PS1_HOOK(get_exe_for_disc)(boot_disc) : NULL;

    ps1_mmio_init(&cpu);
    ps1_bios_init(&cpu);
    pal_gfx_init();
    pal_audio_init();
    ps1_overlay_init(&cpu);
    if (g_active_exe && g_active_exe->overlay_registry) {
        u32 ovl_cnt = g_active_exe->overlay_registry_count ? *g_active_exe->overlay_registry_count : 0u;
        ps1_overlay_set_registry((const Ps1OverlayEntry *)g_active_exe->overlay_registry,
                                 ovl_cnt, g_active_exe->overlay_load_addr);
    }
#ifdef PS1_SPLIT_RUNNER
    else {
        u32 ovl_cnt = 0u, ovl_load = 0u;
        const Ps1OverlayEntry *ovl_reg = ps1_module_host_get_overlays(&ovl_cnt, &ovl_load);
        if (ovl_reg && ovl_cnt > 0u) {
            ps1_overlay_set_registry(ovl_reg, ovl_cnt, ovl_load);
        }
    }
#endif

    if (load_boot_exe(&cpu, boot_disc) != 0) {
        pal_3ds_log("Warning: boot PS-X EXE not found; using default entry state\n");
        cpu.pc = 0x80010000u;
        cpu.r[29] = 0x801FFF00u;
        cpu.r[30] = 0x801FFF00u;
        cpu.r[31] = 0x80000000u;
    }

    if (PS1_HOOK(on_boot)) {
        PS1_HOOK(on_boot)(&cpu, boot_disc);
    }
    ps1_mem_init();

    const char *game_label = (g_active_exe && g_active_exe->exe_name) ? g_active_exe->exe_name : "PS1";
#ifdef PS1_HAVE_PAL_CONFIG
    const PalConfig *cfg = pal_get_config();
    if (cfg && cfg->game_id && cfg->game_id[0] != '\0') {
        game_label = cfg->game_id;
    }
#endif
    pal_3ds_log("Starting recompiled %s at PC=0x%08X GP=0x%08X SP=0x%08X\n",
                 game_label, cpu.pc, cpu.r[28], cpu.r[29]);

    ps1_recomp_entry(&cpu);

    free(cpu.ram);
    free(cpu.scratch);
    return 0;
}
