#include <3ds.h>
#include <citro3d.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "pal_3ds.h"
#include "pal_config.h"
#ifdef PS1_SPLIT_RUNNER
#include "ps1_hooks_internal.h"
extern int pal_runner_select_and_load_game(int argc, char **argv);
/* 256 KB main thread stack (libctru default is only 32 KB, too small for libcurl/mbedTLS) */
u32 __stacksize__ = 256u * 1024u;
#endif

extern int __real_main(int argc, char **argv);

static const PalConfig sDefaultConfig = {
    .game_id             = "ps1_game",
    .title_short         = "PS1 RECOMP",
    .sdmc_dir            = "sdmc:/ps1",
    .disc_path_fmt       = "sdmc:/ps1/disc%d.bin",
    .memcard_paths       = { "sdmc:/ps1/mc1.mcr", "sdmc:/ps1/mc2.mcr" },
    .disc_count          = 1,
    .forced_boot_disc    = 0,
    .disc_titles         = { "DISC 1", NULL, NULL, NULL },
    .disc_subtitles      = { "MAIN GAME", NULL, NULL, NULL },
    .target_fps          = 30,
    .widescreen_hor_plus = true,
    .fps_visible_default = false,
    .enable_port_toggle  = false,
    .ui_theme = {
        .bg_r0 = 8,   .bg_g0 = 14, .bg_b0 = 20,
        .bg_r1 = 11,  .bg_g1 = 18, .bg_b1 = 26,
        .frame_r = 34, .frame_g = 72, .frame_b = 104,
        .accent_r = 90, .accent_g = 195, .accent_b = 245,
        .text_r = 230, .text_g = 245, .text_b = 255,
        .muted_r = 120, .muted_g = 165, .muted_b = 195,
    },
    .gfx = {
        .soften_fb_blur        = false,
        .widen_radial_vignette = false,
        .widen_scope_mask      = false,
        .extend_scanlines        = false,
        .vram_mirror_min_y       = 0,
        .max_mid_snaps_3d        = 0,
        .mid_snap_3d_poly_thresh = 0,
    },
};

__attribute__((weak)) const PalConfig *pal_get_config(void)
{
#ifdef PS1_SPLIT_RUNNER
    const PalConfig *loaded = ps1_module_host_get_config();
    if (loaded) return loaded;
#endif
    return &sDefaultConfig;
}

static bool sShowFps = false;

#if defined(DEBUG_LOG) && (DEBUG_LOG != 0)
static FILE *sLogFp = NULL;
static bool  sLogTried = false;
#endif

void pal_3ds_log(const char *fmt, ...)
{
    if (!fmt) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
    svcOutputDebugString(buf, (s32)n);

#if defined(DEBUG_LOG) && (DEBUG_LOG != 0)
    if (!sLogTried) {
        sLogTried = true;
        const PalConfig *cfg = pal_get_config();
        const char *dir = (cfg && cfg->sdmc_dir && cfg->sdmc_dir[0]) ? cfg->sdmc_dir : "sdmc:/ps1";
        const char *gid = (cfg && cfg->game_id && cfg->game_id[0]) ? cfg->game_id : "ps1_game";
        mkdir(dir, 0777);
        char log_path[128];
        snprintf(log_path, sizeof(log_path), "%s/%s_log.txt", dir, gid);
        sLogFp = fopen(log_path, "w");
    }
    if (sLogFp) {
        fwrite(buf, 1, (size_t)n, sLogFp);
        fflush(sLogFp);
    }
#endif
}

void pal_fps_toggle(void)
{
    sShowFps = !sShowFps;
    pal_bottom_ui_set_fps_visible(sShowFps ? 1 : 0);
}

void pal_fps_update(void)
{
    static u64 sLastTick = 0;
    static u32 sFrames = 0;
    u64 now = svcGetSystemTick();
    if (sLastTick == 0) {
        sLastTick = now;
        pal_bottom_ui_on_frame(0.0, sShowFps ? 1 : 0, 0);
        return;
    }
    sFrames++;
    u64 dt = now - sLastTick;
    if (dt < ((u64)SYSCLOCK_ARM11 / 4ULL)) {
        pal_bottom_ui_on_frame(0.0, sShowFps ? 1 : 0, 0);
        return;
    }
    double fps = (double)sFrames * (double)SYSCLOCK_ARM11 / (double)dt;
    pal_bottom_ui_on_frame(fps, sShowFps ? 1 : 0, 1);
    sFrames = 0;
    sLastTick = now;
}

static void pal_cleanup(void)
{
#if defined(DEBUG_LOG) && (DEBUG_LOG != 0)
    if (sLogFp) {
        fclose(sLogFp);
        sLogFp = NULL;
    }
#endif
    pal_bottom_ui_shutdown();
    romfsExit();
    ndspExit();
    C3D_Fini();
    gfxExit();
}

void pal_apt_check(void)
{
    if (!aptMainLoop()) {
        pal_cleanup();
        exit(0);
    }
}

void pal_vsync_wait(void)
{
    pal_apt_check();
    pal_bottom_ui_tick();
    static u64 sNextVblTick = 0;
    const u64 kVblPeriod = (u64)SYSCLOCK_ARM11 / 60ULL;
    u64 now = svcGetSystemTick();
    if (sNextVblTick == 0) {
        gspWaitForVBlank();
        sNextVblTick = svcGetSystemTick() + kVblPeriod;
        return;
    }
    while (now < sNextVblTick) {
        u64 rem = sNextVblTick - now;
        if (rem > (kVblPeriod / 4ULL)) {
            gspWaitForVBlank();
        } else {
            svcSleepThread((s64)(rem * 1000000000ULL / (u64)SYSCLOCK_ARM11));
        }
        now = svcGetSystemTick();
    }
    sNextVblTick += kVblPeriod;
    if (now > sNextVblTick + kVblPeriod) {
        sNextVblTick = now;
    }
}

int __wrap_main(int argc, char **argv)
{
    gfxInitDefault();
    osSetSpeedupEnable(true);
    APT_SetAppCpuTimeLimit(30);

#ifdef PS1_SPLIT_RUNNER
    if (pal_runner_select_and_load_game(argc, argv) != 0) {
        gfxExit();
        return 0;
    }
#endif

    const PalConfig *cfg = pal_get_config();
    if (cfg && cfg->enable_stereo_3d) {
        gfxSet3D(true);
    }
    C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 4);
    ndspInit();
    romfsInit();

    sShowFps = (cfg && cfg->fps_visible_default);

    int boot_disc = pal_disc_selector_run();
    ps1_cd_set_boot_disc(boot_disc);

    int ret = __real_main(argc, argv);

    pal_cleanup();
    return ret;
}
