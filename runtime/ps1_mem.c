#include "ps1_mem.h"
#include "ps1_pal_shim.h"
#include "ps1_hooks_internal.h"
#include <string.h>

u32 g_ps1_pad_poll_phys = 0u;
static int s_has_vsync_hook = 0;
static int s_has_idle_hook = 0;
static u32 s_vsync_addrs[4] = { 0u, 0u, 0u, 0u };
static u32 s_vsync_count = 0u;

void ps1_mem_init(void) {
    g_ps1_pad_poll_phys = PS1_HOOK(pad_poll_addr)
        ? (PS1_HOOK(pad_poll_addr)() & 0x1FFFFFFFu)
        : 0u;
#ifdef PS1_SPLIT_RUNNER
    ps1_module_host_sync_pad_poll_phys(g_ps1_pad_poll_phys);
#endif

    s_vsync_count = 0u;
    const u32 *vaddrs = NULL;
    u32 vcnt = 0u;
#ifdef PS1_SPLIT_RUNNER
    vaddrs = ps1_module_host_get_vsync_poll_addrs(&vcnt);
#else
    if (ps1_game_vsync_poll_addrs && &ps1_game_vsync_poll_count) {
        vaddrs = ps1_game_vsync_poll_addrs;
        vcnt   = ps1_game_vsync_poll_count;
    }
#endif
    if (vaddrs && vcnt > 0u) {
        if (vcnt > 4u) vcnt = 4u;
        for (u32 i = 0; i < vcnt; i++) {
            s_vsync_addrs[i] = vaddrs[i] & 0x1FFFFFFFu;
        }
        s_vsync_count = vcnt;
    }

    s_has_vsync_hook = (s_vsync_count > 0u) || (PS1_HOOK(is_vsync_poll_addr) != NULL);
    s_has_idle_hook  = (PS1_HOOK(is_idle_thread) != NULL);
}

static inline int is_vsync_poll_fast(u32 phys) {
    if (s_vsync_count > 0u) {
        for (u32 i = 0; i < s_vsync_count; i++) {
            if (phys == s_vsync_addrs[i]) return 1;
        }
        return 0;
    }
    return PS1_HOOK(is_vsync_poll_addr) ? PS1_HOOK(is_vsync_poll_addr)(phys) : 0;
}

static inline u32 ps1_phys_addr(u32 addr) {
    return addr & 0x1FFFFFFFu;
}

static inline u16 read_le16(const u8 *p) {
    u16 v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline u32 read_le32(const u8 *p) {
    u32 v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static inline void write_le16(u8 *p, u16 v) {
    memcpy(p, &v, sizeof(v));
}

static inline void write_le32(u8 *p, u32 v) {
    memcpy(p, &v, sizeof(v));
}

u8 ps1_r8(Ps1Cpu *cpu, u32 addr) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return 0;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        return cpu->ram[phys & PS1_RAM_MASK];
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        return cpu->scratch[phys & PS1_SCRATCH_MASK];
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        static u32 s_r8_mmio = 0;
        if ((++s_r8_mmio & 0x3FFFu) == 0u) {
            extern void pal_apt_check(void) __attribute__((weak));
            extern void ps1_pump_audio(Ps1Cpu *cpu);
            if (pal_apt_check) pal_apt_check();
            ps1_pump_audio(cpu);
            ps1_pump_vblank(cpu);
        }
        return (u8)ps1_mmio_read(cpu, phys, 1);
    }
    return 0;
}

u16 ps1_r16(Ps1Cpu *cpu, u32 addr) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return 0;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(g_ps1_pad_poll_phys != 0u && phys == g_ps1_pad_poll_phys, 0)) {
        extern void ps1_bios_refresh_pad(Ps1Cpu *cpu);
        ps1_bios_refresh_pad(cpu);
    }
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        static u32 s_r16_ticks = 0;
        if (__builtin_expect((++s_r16_ticks & 0xFFFFu) == 0u, 0)) {
            if ((s_r16_ticks & 0x3FFFFFu) == 0u) {
                extern void pal_apt_check(void) __attribute__((weak));
                if (pal_apt_check) pal_apt_check();
            }
            ps1_pump_vblank(cpu);
        }
        return read_le16(cpu->ram + (phys & PS1_RAM_MASK));
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        return read_le16(cpu->scratch + (phys & PS1_SCRATCH_MASK));
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        static u32 s_r16_mmio = 0;
        if ((++s_r16_mmio & 0x3FFFu) == 0u) {
            extern void pal_apt_check(void) __attribute__((weak));
            extern void ps1_pump_audio(Ps1Cpu *cpu);
            if (pal_apt_check) pal_apt_check();
            ps1_pump_audio(cpu);
            ps1_pump_vblank(cpu);
#if defined(DEBUG_LOG) && (DEBUG_LOG != 0)
            extern void pal_3ds_log(const char *fmt, ...) __attribute__((weak));
            if (pal_3ds_log && (s_r16_mmio & 0xFFFFu) == 0u) {
                pal_3ds_log("[POLL-R16-MMIO] phys=0x%08X pc=0x%08X ra=0x%08X\n", phys, cpu->pc, cpu->r[31]);
            }
#endif
        }
        return (u16)ps1_mmio_read(cpu, phys, 2);
    }
    return 0;
}

u32 ps1_r32(Ps1Cpu *cpu, u32 addr) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return 0;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(s_has_vsync_hook && is_vsync_poll_fast(phys), 0)) {
        static u32 s_vsync_poll = 0;
        if ((++s_vsync_poll & 31u) == 0u) {
            ps1_pump_vblank(cpu);
        }
    } else {
        static u32 s_r32_ticks = 0;
        if (__builtin_expect((++s_r32_ticks & 0xFFu) == 0u, 0)) {
            extern int g_ps1_cur_thread;
            int is_idle = s_has_idle_hook ? PS1_HOOK(is_idle_thread)(g_ps1_cur_thread) : 0;
            u32 vbl_mask = s_has_vsync_hook ? 0xFFFFFu : 0xFFFFu;
            if (is_idle || (s_r32_ticks & vbl_mask) == 0u) {
                if ((s_r32_ticks & 0x3FFFFFu) == 0u) {
                    extern void pal_apt_check(void) __attribute__((weak));
                    if (pal_apt_check) pal_apt_check();
                }
                ps1_pump_vblank(cpu);
            } else if ((s_r32_ticks & 0x3FFFu) == 0u) {
                extern void ps1_pump_audio(Ps1Cpu *cpu);
                ps1_pump_audio(cpu);
            }
        }
    }
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        return read_le32(cpu->ram + (phys & PS1_RAM_MASK));
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        return read_le32(cpu->scratch + (phys & PS1_SCRATCH_MASK));
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        return ps1_mmio_read(cpu, phys, 4);
    }
    return 0;
}

void ps1_w8(Ps1Cpu *cpu, u32 addr, u32 val) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return;
    }
    /* Ignore writes when COP0 Status.IsC (bit 16: Isolate Cache) is set */
    if (__builtin_expect(cpu->cop0[12] & 0x00010000u, 0)) {
        return;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        cpu->ram[phys & PS1_RAM_MASK] = (u8)val;
        return;
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        cpu->scratch[phys & PS1_SCRATCH_MASK] = (u8)val;
        return;
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        ps1_mmio_write(cpu, phys, val & 0xFFu, 1);
        return;
    }
}

void ps1_w16(Ps1Cpu *cpu, u32 addr, u32 val) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return;
    }
    if (__builtin_expect(cpu->cop0[12] & 0x00010000u, 0)) {
        return;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        write_le16(cpu->ram + (phys & PS1_RAM_MASK), (u16)val);
        return;
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        write_le16(cpu->scratch + (phys & PS1_SCRATCH_MASK), (u16)val);
        return;
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        ps1_mmio_write(cpu, phys, val & 0xFFFFu, 2);
        return;
    }
}

void ps1_w32(Ps1Cpu *cpu, u32 addr, u32 val) {
    if (__builtin_expect(addr >= 0xFFFE0000u, 0)) {
        return;
    }
    if (__builtin_expect(cpu->cop0[12] & 0x00010000u, 0)) {
        return;
    }
    u32 phys = ps1_phys_addr(addr);
    if (__builtin_expect(phys < 0x00800000u, 1)) {
        write_le32(cpu->ram + (phys & PS1_RAM_MASK), val);
        return;
    }
    if (phys >= 0x1F800000u && phys < 0x1F800400u) {
        write_le32(cpu->scratch + (phys & PS1_SCRATCH_MASK), val);
        return;
    }
    if (phys >= 0x1F801000u && phys < 0x1F803000u) {
        ps1_mmio_write(cpu, phys, val, 4);
        return;
    }
}
