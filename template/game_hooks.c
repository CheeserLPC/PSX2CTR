#include "pal_config.h"
#include "ps1_game_hooks.h"

static const PalConfig sGameConfig = {
    .game_id             = "my_ps1_game",
    .title_short         = "PS1 RECOMP",
    .sdmc_dir            = "sdmc:/my_ps1_game",
    .disc_path_fmt       = "sdmc:/my_ps1_game/disc%d.bin",
    .memcard_paths       = { "sdmc:/my_ps1_game/mc1.mcr", "sdmc:/my_ps1_game/mc2.mcr" },
    .disc_count          = 1,
    .forced_boot_disc    = 0,
    .disc_titles         = { "DISC 1", NULL, NULL, NULL },
    .disc_subtitles      = { "MAIN GAME", NULL, NULL, NULL },
    .target_fps          = 30,
    .enforce_fps_cap     = false,
    .audio_gain_q8       = 256, /* +0 dB unity gain */
    .widescreen_hor_plus  = true,
    .default_aspect       = PAL_ASPECT_FULL,
    .enable_stereo_3d     = false,
    .stereo_depth_scale   = 18.0f,
    .stereo_convergence   = 900.0f,
    .fps_visible_default  = false,
    .enable_port_toggle  = false,
    .enable_aspect_toggle = false,
    .ui_theme = {
        .bg_r0 = 8,  .bg_g0 = 14, .bg_b0 = 20,
        .bg_r1 = 11, .bg_g1 = 18, .bg_b1 = 26,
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
        .max_mid_snaps_3d        = 0, /* 0 = default cap (2 in 3D scenes, 32 in 2D menus); <0 = uncapped (32) */
        .mid_snap_3d_poly_thresh = 0, /* 0 = default threshold (64 polys) */
    },
};

const PalConfig *pal_get_config(void)
{
    return &sGameConfig;
}
