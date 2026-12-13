#ifndef PAL_CONFIG_H
#define PAL_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t bg_r0, bg_g0, bg_b0;
    uint8_t bg_r1, bg_g1, bg_b1;
    uint8_t frame_r, frame_g, frame_b;
    uint8_t accent_r, accent_g, accent_b;
    uint8_t text_r, text_g, text_b;
    uint8_t muted_r, muted_g, muted_b;
} PalUiTheme;

typedef struct {
    bool soften_fb_blur;        /* Soften semi-transparent prev-FB quad feedback blur + Hor+ edge stretch */
    bool widen_radial_vignette; /* Expand 4:3 radial Gouraud vignette wedges to 5:3 edges */
    bool widen_scope_mask;      /* Expand 2D pure-black scope mask polygons to 5:3 edges */
    bool extend_scanlines;      /* Extend 1px horizontal full-width scanline rects vertically to proj edges */
    int  vram_mirror_min_y;       /* If > 0, mirror untex/tex rects with vy >= this value into CPU VRAM */
    int  max_mid_snaps_3d;        /* Max mid-frame FB feedback snapshots in 3D scenes (0 = default 2, <0 = uncapped 32) */
    int  mid_snap_3d_poly_thresh; /* Poly count above which max_mid_snaps_3d applies (0 = default 64) */
} PalGfxHeuristics;

typedef enum {
    PAL_ASPECT_FULL     = 0, /* Full 400x240 top screen (Hor+ if widescreen_hor_plus, stretched 5:3 otherwise) */
    PAL_ASPECT_PILLAR43 = 1, /* 4:3 pillarboxed (320x240 centered with 40px black sidebars) */
} PalAspectMode;

typedef struct {
    const char *game_id;          /* Short folder/ID, e.g. "my_game" */
    const char *title_short;      /* Header right label, e.g. "MY PS1 GAME" */
    const char *sdmc_dir;         /* e.g. "sdmc:/my_game" */
    const char *disc_path_fmt;    /* e.g. "sdmc:/my_game/disc%d.bin" */
    const char *memcard_paths[2]; /* e.g. "sdmc:/my_game/mc1.mcr", "sdmc:/my_game/mc2.mcr" */
    int         disc_count;       /* 1..4 */
    int         forced_boot_disc; /* 0 = selector/auto-boot, 1..4 = skip selector and boot disc N directly */
    const char *disc_titles[4];   /* Optional per-disc labels for selector */
    const char *disc_subtitles[4];
    int         target_fps;       /* 30 or 60 (controls FPS color thresholds, and cap if enforce_fps_cap) */
    bool        enforce_fps_cap;  /* If true, pace C3D frame presentation to target_fps */
    int         audio_gain_q8;    /* Master audio gain in Q8.8 fixed-point (0 or 256 = +0 dB, 640 = +8 dB) */
    bool        widescreen_hor_plus;
    PalAspectMode default_aspect; /* PAL_ASPECT_FULL (default) or PAL_ASPECT_PILLAR43 */
    bool        enable_stereo_3d;   /* Enable 3DS stereoscopic 3D top-screen rendering */
    float       stereo_depth_scale; /* Disparity scale in PS1 px at full slider (0.0 = default 18.0f) */
    float       stereo_convergence; /* Zero-parallax GTE SZ distance (0.0 = default 900.0f) */
    bool        fps_visible_default;
    bool        enable_port_toggle;   /* Opt-in built-in bottom-screen CTRL PORT (P1/P2) button */
    bool        enable_aspect_toggle; /* Opt-in built-in bottom-screen DISPLAY (STRETCH/4:3) button */
    PalUiTheme  ui_theme;
    PalGfxHeuristics gfx;
    bool        enable_800px_2d;    /* Enable 800x240 wide top-screen mode when 3D slider is off (ignored on Old 2DS) */
    int         crop_top;           /* Optional top vertical crop in PS1 240p lines (0 = disabled) */
    int         crop_bottom;        /* Optional bottom vertical crop in PS1 240p lines (0 = disabled) */
} PalConfig;

/* Games override this weak function in game_hooks.c to customize SDK behavior. */
const PalConfig *pal_get_config(void);

#ifdef __cplusplus
}
#endif

#endif /* PAL_CONFIG_H */
