#include <3ds.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "pal_3ds.h"
#include "pal_config.h"
#include "ps1_hooks_internal.h"

/* =========================================================================
 * Generic Themeable Bottom-Screen UI (320x240, GSP_BGR8_OES, 90 deg CCW)
 *
 * Provides:
 *   - Multi-disc selector (1..4 discs) driven by PalConfig
 *   - Persistent in-game header: BOOTING -> DISC N -> animated LOADING...
 *   - Optional FPS readout (L+R) & optional CTRL PORT toggle button
 *   - Pluggable game font hooks with built-in 5x7 fallback font
 *   - Generic touch-widget registration API
 * ========================================================================= */

#define FB_W 320
#define FB_H 240
#define PAL_UI_MAX_WIDGETS 8

typedef struct {
    bool              used;
    int               x, y, w, h;
    PalUiWidgetDrawFn draw_cb;
    PalUiWidgetTapFn  tap_cb;
    void             *user_data;
} UiWidget;

static UiWidget sWidgets[PAL_UI_MAX_WIDGETS];
static bool     sCustomFontLoaded = false;

static inline u8 lerp_u8(u8 a, u8 b, int num, int den)
{
    int v = (int)a + (((int)b - (int)a) * num) / den;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (u8)v;
}

static inline u8 scale_u8(u8 a, int num, int den)
{
    int v = ((int)a * num) / den;
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    return (u8)v;
}

static const PalUiTheme *get_theme(void)
{
    static const PalUiTheme kFallbackTheme = {
        .bg_r0 = 8,   .bg_g0 = 14, .bg_b0 = 20,
        .bg_r1 = 11,  .bg_g1 = 18, .bg_b1 = 26,
        .frame_r = 34, .frame_g = 72, .frame_b = 104,
        .accent_r = 90, .accent_g = 195, .accent_b = 245,
        .text_r = 230, .text_g = 245, .text_b = 255,
        .muted_r = 120, .muted_g = 165, .muted_b = 195,
    };
    const PalConfig *cfg = pal_get_config();
    return cfg ? &cfg->ui_theme : &kFallbackTheme;
}

static void format_disc_path(char *out, size_t out_sz, int disc_num)
{
    const PalConfig *cfg = pal_get_config();
    const char *fmt = (cfg && cfg->disc_path_fmt && cfg->disc_path_fmt[0] != '\0')
                    ? cfg->disc_path_fmt
                    : "sdmc:/ps1/disc%d.bin";
    snprintf(out, out_sz, fmt, disc_num);
}

/* =========================================================================
 * 320x240 Bottom-Screen Software Renderer (GSP_BGR8_OES, 90 deg CCW)
 * ========================================================================= */

void pal_ui_put_px(u8 *fb, int x, int y, u8 r, u8 g, u8 b)
{
    if (!fb || (unsigned)x >= FB_W || (unsigned)y >= FB_H) return;
    u8 *p = fb + ((x * FB_H) + (FB_H - 1 - y)) * 3;
    p[0] = b;
    p[1] = g;
    p[2] = r;
}

void pal_ui_blend_px(u8 *fb, int x, int y, u8 r, u8 g, u8 b, u8 alpha)
{
    if (!fb || (unsigned)x >= FB_W || (unsigned)y >= FB_H) return;
    u8 *p = fb + ((x * FB_H) + (FB_H - 1 - y)) * 3;
    u32 inv = 255u - (u32)alpha;
    p[0] = (u8)(((u32)p[0] * inv + (u32)b * alpha) >> 8);
    p[1] = (u8)(((u32)p[1] * inv + (u32)g * alpha) >> 8);
    p[2] = (u8)(((u32)p[2] * inv + (u32)r * alpha) >> 8);
}

static void fill_rect(u8 *fb, int x, int y, int w, int h, u8 r, u8 g, u8 b)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > FB_W ? FB_W : (x + w);
    int y1 = (y + h) > FB_H ? FB_H : (y + h);
    for (int cx = x0; cx < x1; cx++) {
        u8 *col = fb + (cx * FB_H) * 3;
        for (int cy = y0; cy < y1; cy++) {
            u8 *p = col + (FB_H - 1 - cy) * 3;
            p[0] = b;
            p[1] = g;
            p[2] = r;
        }
    }
}

static void fill_rect_scanline(u8 *fb, int x, int y, int w, int h,
                               u8 r0, u8 g0, u8 b0, u8 r1, u8 g1, u8 b1)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w) > FB_W ? FB_W : (x + w);
    int y1 = (y + h) > FB_H ? FB_H : (y + h);
    for (int cx = x0; cx < x1; cx++) {
        u8 *col = fb + (cx * FB_H) * 3;
        for (int cy = y0; cy < y1; cy++) {
            u8 *p = col + (FB_H - 1 - cy) * 3;
            if (cy & 1) {
                p[0] = b1; p[1] = g1; p[2] = r1;
            } else {
                p[0] = b0; p[1] = g0; p[2] = r0;
            }
        }
    }
}

static void draw_rect_outline(u8 *fb, int x, int y, int w, int h, u8 r, u8 g, u8 b)
{
    fill_rect(fb, x, y, w, 1, r, g, b);
    fill_rect(fb, x, y + h - 1, w, 1, r, g, b);
    fill_rect(fb, x, y, 1, h, r, g, b);
    fill_rect(fb, x + w - 1, y, 1, h, r, g, b);
}

static void draw_corner_brackets(u8 *fb, int x, int y, int w, int h, int len, u8 r, u8 g, u8 b)
{
    fill_rect(fb, x, y, len, 1, r, g, b);
    fill_rect(fb, x, y, 1, len, r, g, b);
    fill_rect(fb, x + w - len, y, len, 1, r, g, b);
    fill_rect(fb, x + w - 1, y, 1, len, r, g, b);
    fill_rect(fb, x, y + h - 1, len, 1, r, g, b);
    fill_rect(fb, x, y + h - len, 1, len, r, g, b);
    fill_rect(fb, x + w - len, y + h - 1, len, 1, r, g, b);
    fill_rect(fb, x + w - 1, y + h - len, 1, len, r, g, b);
}

static void draw_cursor_tri(u8 *fb, int x, int y, u8 r, u8 g, u8 b)
{
    for (int dy = -4; dy <= 4; dy++) {
        int span = 5 - (dy < 0 ? -dy : dy);
        for (int dx = 0; dx < span; dx++) {
            pal_ui_put_px(fb, x + dx, y + dy, r, g, b);
        }
    }
}

/* =========================================================================
 * Pluggable Font Renderer + Built-In 5x7 Fallback Font
 * ========================================================================= */

static int measure_char_ui(char ch)
{
    if (sCustomFontLoaded && PS1_HOOK(ui_measure_char)) {
        int w = PS1_HOOK(ui_measure_char)(ch);
        if (w > 0) return w;
    }
    return 6;
}

static int measure_text_ui(const char *s)
{
    int w = 0;
    while (s && *s) {
        w += measure_char_ui(*s++);
    }
    return w;
}

static void draw_char_fallback(u8 *fb, int x, int y, char ch, u8 r, u8 g, u8 b)
{
    if (ch >= 'a' && ch <= 'z') ch -= 32;
    static const u8 kGlyphs[48][7] = {
        {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, /* 0: 0 */
        {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, /* 1: 1 */
        {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}, /* 2: 2 */
        {0x0E,0x11,0x01,0x06,0x01,0x11,0x0E}, /* 3: 3 */
        {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, /* 4: 4 */
        {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, /* 5: 5 */
        {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, /* 6: 6 */
        {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, /* 7: 7 */
        {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, /* 8: 8 */
        {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, /* 9: 9 */
        {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}, /* 10: A */
        {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, /* 11: B */
        {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, /* 12: C */
        {0x1E,0x11,0x11,0x11,0x11,0x11,0x1E}, /* 13: D */
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, /* 14: E */
        {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, /* 15: F */
        {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, /* 16: G */
        {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, /* 17: H */
        {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, /* 18: I */
        {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, /* 19: J */
        {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, /* 20: K */
        {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, /* 21: L */
        {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, /* 22: M */
        {0x11,0x19,0x15,0x13,0x11,0x11,0x11}, /* 23: N */
        {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, /* 24: O */
        {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, /* 25: P */
        {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, /* 26: Q */
        {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, /* 27: R */
        {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, /* 28: S */
        {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, /* 29: T */
        {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, /* 30: U */
        {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, /* 31: V */
        {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}, /* 32: W */
        {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, /* 33: X */
        {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}, /* 34: Y */
        {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, /* 35: Z */
        {0x00,0x00,0x00,0x0E,0x00,0x00,0x00}, /* 36: - */
        {0x00,0x00,0x00,0x00,0x00,0x00,0x04}, /* 37: . */
        {0x00,0x04,0x00,0x00,0x00,0x04,0x00}, /* 38: : */
        {0x01,0x02,0x02,0x04,0x08,0x08,0x10}, /* 39: / */
        {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, /* 40: % */
        {0x04,0x04,0x04,0x04,0x04,0x00,0x04}, /* 41: ! */
        {0x0E,0x11,0x01,0x02,0x04,0x00,0x04}, /* 42: ? */
        {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, /* 43: ( */
        {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, /* 44: ) */
        {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, /* 45: + */
        {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, /* 46: _ */
        {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, /* 47: space */
    };
    int gi = -1;
    if (ch >= '0' && ch <= '9') gi = ch - '0';
    else if (ch >= 'A' && ch <= 'Z') gi = 10 + (ch - 'A');
    else if (ch == '-') gi = 36;
    else if (ch == '.') gi = 37;
    else if (ch == ':') gi = 38;
    else if (ch == '/') gi = 39;
    else if (ch == '%') gi = 40;
    else if (ch == '!') gi = 41;
    else if (ch == '?') gi = 42;
    else if (ch == '(') gi = 43;
    else if (ch == ')') gi = 44;
    else if (ch == '+') gi = 45;
    else if (ch == '_') gi = 46;
    else if (ch == ' ') gi = 47;
    if (gi < 0) return;

    for (int gy = 0; gy < 7; gy++) {
        u8 row = kGlyphs[gi][gy];
        for (int gx = 0; gx < 5; gx++) {
            if (row & (0x10 >> gx)) {
                pal_ui_put_px(fb, x + gx, y + 2 + gy, r, g, b);
            }
        }
    }
}

static void draw_text_ui(u8 *fb, int x, int y, const char *s, u8 r, u8 g, u8 b, bool shadow)
{
    if (!s) return;
    while (*s) {
        char ch = *s++;
        if (sCustomFontLoaded && PS1_HOOK(ui_draw_char) &&
            PS1_HOOK(ui_draw_char)(fb, x, y, ch, r, g, b, shadow ? 1 : 0)) {
            x += measure_char_ui(ch);
            continue;
        }
        if (shadow) draw_char_fallback(fb, x + 1, y + 1, ch, 0, 6, 8);
        draw_char_fallback(fb, x, y, ch, r, g, b);
        x += 6;
    }
}

/* =========================================================================
 * Render Frame & Main Disc Selector Loop
 * ========================================================================= */

static void draw_themed_background(u8 *fb, const PalUiTheme *th)
{
    fill_rect_scanline(fb, 0, 0, FB_W, FB_H,
                       th->bg_r0, th->bg_g0, th->bg_b0,
                       th->bg_r1, th->bg_g1, th->bg_b1);
    if (PS1_HOOK(ui_draw_frame) && PS1_HOOK(ui_draw_frame)(fb)) {
        return;
    }
    draw_rect_outline(fb, 6, 6, FB_W - 12, FB_H - 12, th->frame_r, th->frame_g, th->frame_b);
    draw_corner_brackets(fb, 4, 4, FB_W - 8, FB_H - 8, 10, th->accent_r, th->accent_g, th->accent_b);
}

static void render_disc_ui(u8 *fb, int disc_count,
                           int sel, const bool avail[4],
                           bool timer_active, int auto_frames, int max_frames,
                           u32 frame_cnt, bool confirming)
{
    const PalConfig *cfg = pal_get_config();
    const PalUiTheme *th = get_theme();
    static const char *const kSlotNum[4] = { "01", "02", "03", "04" };

    draw_themed_background(fb, th);

    /* Top Header Bar */
    u8 hdr_r0 = lerp_u8(th->bg_r0, th->frame_r, 1, 3);
    u8 hdr_g0 = lerp_u8(th->bg_g0, th->frame_g, 1, 3);
    u8 hdr_b0 = lerp_u8(th->bg_b0, th->frame_b, 1, 3);
    u8 hdr_r1 = lerp_u8(th->bg_r1, th->frame_r, 2, 5);
    u8 hdr_g1 = lerp_u8(th->bg_g1, th->frame_g, 2, 5);
    u8 hdr_b1 = lerp_u8(th->bg_b1, th->frame_b, 2, 5);
    u8 hdr_bd_r = lerp_u8(th->frame_r, th->accent_r, 1, 2);
    u8 hdr_bd_g = lerp_u8(th->frame_g, th->accent_g, 1, 2);
    u8 hdr_bd_b = lerp_u8(th->frame_b, th->accent_b, 1, 2);

    fill_rect_scanline(fb, 12, 12, FB_W - 24, 22, hdr_r0, hdr_g0, hdr_b0, hdr_r1, hdr_g1, hdr_b1);
    draw_rect_outline(fb, 12, 12, FB_W - 24, 22, hdr_bd_r, hdr_bd_g, hdr_bd_b);
    fill_rect(fb, 18, 19, 6, 8, th->accent_r, th->accent_g, th->accent_b);
    draw_text_ui(fb, 30, 17, "DISC SELECT", th->text_r, th->text_g, th->text_b, true);

    const char *hdr_r = (cfg && cfg->title_short && cfg->title_short[0]) ? cfg->title_short : "PS1 RECOMP";
    int hdr_rw = measure_text_ui(hdr_r);
    draw_text_ui(fb, FB_W - 18 - hdr_rw, 17, hdr_r, th->muted_r, th->muted_g, th->muted_b, true);

    /* Subtle pulse for selected highlight */
    int phase = (int)(frame_cnt & 63u);
    int tri = (phase < 32) ? phase : (63 - phase);
    u8 pulse_r = confirming ? 255 : lerp_u8(th->accent_r, 255, tri, 62);
    u8 pulse_g = confirming ? 255 : lerp_u8(th->accent_g, 255, tri, 62);
    u8 pulse_b = confirming ? 255 : lerp_u8(th->accent_b, 255, tri, 62);

    /* Disc Cards (layout scales cleanly for 1..4 discs) */
    int start_y = (disc_count >= 4) ? 40 : 44;
    int step_y  = (disc_count >= 4) ? 38 : 50;
    int card_h  = (disc_count >= 4) ? 34 : 42;

    for (int i = 0; i < disc_count; i++) {
        int d = i + 1;
        bool is_sel = (sel == d);
        bool ok = avail[i];
        int cy = start_y + i * step_y;
        int cx = 14;
        int cw = FB_W - 28;
        int ch = card_h;

        if (is_sel) {
            u8 c0_r = confirming && (frame_cnt & 2u) ? lerp_u8(th->frame_r, th->accent_r, 1, 2) : lerp_u8(th->bg_r0, th->frame_r, 2, 3);
            u8 c0_g = confirming && (frame_cnt & 2u) ? lerp_u8(th->frame_g, th->accent_g, 1, 2) : lerp_u8(th->bg_g0, th->frame_g, 2, 3);
            u8 c0_b = confirming && (frame_cnt & 2u) ? lerp_u8(th->frame_b, th->accent_b, 1, 2) : lerp_u8(th->bg_b0, th->frame_b, 2, 3);
            u8 c1_r = lerp_u8(c0_r, th->accent_r, 1, 5);
            u8 c1_g = lerp_u8(c0_g, th->accent_g, 1, 5);
            u8 c1_b = lerp_u8(c0_b, th->accent_b, 1, 5);

            fill_rect_scanline(fb, cx, cy, cw, ch, c0_r, c0_g, c0_b, c1_r, c1_g, c1_b);
            draw_rect_outline(fb, cx, cy, cw, ch, pulse_r, pulse_g, pulse_b);
            draw_rect_outline(fb, cx + 1, cy + 1, cw - 2, ch - 2, hdr_bd_r, hdr_bd_g, hdr_bd_b);
            fill_rect(fb, cx + 2, cy + 2, 4, ch - 4, pulse_r, pulse_g, pulse_b);
            draw_cursor_tri(fb, cx + 12, cy + ch / 2, th->text_r, th->text_g, th->text_b);
        } else if (ok) {
            fill_rect_scanline(fb, cx, cy, cw, ch,
                               lerp_u8(th->bg_r0, th->frame_r, 1, 4),
                               lerp_u8(th->bg_g0, th->frame_g, 1, 4),
                               lerp_u8(th->bg_b0, th->frame_b, 1, 4),
                               lerp_u8(th->bg_r1, th->frame_r, 1, 3),
                               lerp_u8(th->bg_g1, th->frame_g, 1, 3),
                               lerp_u8(th->bg_b1, th->frame_b, 1, 3));
            draw_rect_outline(fb, cx, cy, cw, ch, th->frame_r, th->frame_g, th->frame_b);
        } else {
            fill_rect_scanline(fb, cx, cy, cw, ch,
                               th->bg_r0, th->bg_g0, th->bg_b0,
                               th->bg_r1, th->bg_g1, th->bg_b1);
            draw_rect_outline(fb, cx, cy, cw, ch,
                              scale_u8(th->frame_r, 2, 3),
                              scale_u8(th->frame_g, 2, 3),
                              scale_u8(th->frame_b, 2, 3));
        }

        /* Slot number badge box */
        int bx = cx + 24;
        int bh = (ch >= 40) ? 24 : 20;
        int by = cy + (ch - bh) / 2;
        if (is_sel) {
            fill_rect(fb, bx, by, 26, bh, th->frame_r, th->frame_g, th->frame_b);
            draw_rect_outline(fb, bx, by, 26, bh, th->accent_r, th->accent_g, th->accent_b);
            int nw = measure_text_ui(kSlotNum[i]);
            draw_text_ui(fb, bx + (26 - nw) / 2, by + (bh - 10) / 2, kSlotNum[i],
                         th->text_r, th->text_g, th->text_b, true);
        } else if (ok) {
            fill_rect(fb, bx, by, 26, bh,
                      lerp_u8(th->bg_r0, th->frame_r, 1, 3),
                      lerp_u8(th->bg_g0, th->frame_g, 1, 3),
                      lerp_u8(th->bg_b0, th->frame_b, 1, 3));
            draw_rect_outline(fb, bx, by, 26, bh, hdr_bd_r, hdr_bd_g, hdr_bd_b);
            int nw = measure_text_ui(kSlotNum[i]);
            draw_text_ui(fb, bx + (26 - nw) / 2, by + (bh - 10) / 2, kSlotNum[i],
                         th->muted_r, th->muted_g, th->muted_b, true);
        } else {
            fill_rect(fb, bx, by, 26, bh, th->bg_r0, th->bg_g0, th->bg_b0);
            draw_rect_outline(fb, bx, by, 26, bh,
                              scale_u8(th->frame_r, 2, 3),
                              scale_u8(th->frame_g, 2, 3),
                              scale_u8(th->frame_b, 2, 3));
            int nw = measure_text_ui(kSlotNum[i]);
            draw_text_ui(fb, bx + (26 - nw) / 2, by + (bh - 10) / 2, kSlotNum[i],
                         scale_u8(th->muted_r, 1, 2),
                         scale_u8(th->muted_g, 1, 2),
                         scale_u8(th->muted_b, 1, 2), false);
        }

        char default_title[16];
        snprintf(default_title, sizeof(default_title), "DISC %d", d);
        const char *dtitle = (cfg && cfg->disc_titles[i] && cfg->disc_titles[i][0])
                           ? cfg->disc_titles[i] : default_title;
        const char *dsub = (cfg && cfg->disc_subtitles[i] && cfg->disc_subtitles[i][0])
                         ? cfg->disc_subtitles[i] : "";

        int tx = cx + 60;
        int y_title = cy + (dsub[0] ? ((ch >= 40) ? 7 : 4) : ((ch - 10) / 2));
        int y_sub   = cy + ((ch >= 40) ? 23 : 18);

        if (is_sel) {
            draw_text_ui(fb, tx, y_title, dtitle, th->text_r, th->text_g, th->text_b, true);
            if (dsub[0]) draw_text_ui(fb, tx, y_sub, dsub, th->accent_r, th->accent_g, th->accent_b, true);
        } else if (ok) {
            draw_text_ui(fb, tx, y_title, dtitle,
                         lerp_u8(th->muted_r, th->text_r, 1, 2),
                         lerp_u8(th->muted_g, th->text_g, 1, 2),
                         lerp_u8(th->muted_b, th->text_b, 1, 2), true);
            if (dsub[0]) draw_text_ui(fb, tx, y_sub, dsub, th->muted_r, th->muted_g, th->muted_b, true);
        } else {
            draw_text_ui(fb, tx, y_title, dtitle,
                         scale_u8(th->muted_r, 1, 2),
                         scale_u8(th->muted_g, 1, 2),
                         scale_u8(th->muted_b, 1, 2), false);
            if (dsub[0]) {
                draw_text_ui(fb, tx, y_sub, dsub,
                             scale_u8(th->muted_r, 2, 5),
                             scale_u8(th->muted_g, 2, 5),
                             scale_u8(th->muted_b, 2, 5), false);
            }
        }

        const char *st = ok ? "READY" : "NO DATA";
        int sw_px = measure_text_ui(st);
        int sx = cx + cw - 12 - sw_px;
        int sy = cy + (ch - 10) / 2;
        if (ok) {
            if (is_sel) {
                draw_text_ui(fb, sx, sy, st, th->accent_r, th->accent_g, th->accent_b, true);
            } else {
                draw_text_ui(fb, sx, sy, st, th->muted_r, th->muted_g, th->muted_b, true);
            }
        } else {
            draw_text_ui(fb, sx, sy, st, 125, 76, 76, false);
        }
    }

    /* Bottom Status & Countdown Footer */
    fill_rect(fb, 14, 196, FB_W - 28, 1, th->frame_r, th->frame_g, th->frame_b);

    char status_buf[64];
    if (confirming) {
        snprintf(status_buf, sizeof(status_buf), "BOOTING DISC %d...", sel);
        int sw_px = measure_text_ui(status_buf);
        draw_text_ui(fb, (FB_W - sw_px) / 2, 202, status_buf, th->text_r, th->text_g, th->text_b, true);
    } else if (timer_active) {
        int secs = (auto_frames + 59) / 60;
        snprintf(status_buf, sizeof(status_buf), "AUTO-BOOTING DISC %d IN %dS", sel, secs);
        int sw_px = measure_text_ui(status_buf);
        draw_text_ui(fb, (FB_W - sw_px) / 2, 201, status_buf, 235, 225, 130, true);

        int bar_x = 24;
        int bar_w = FB_W - 48;
        int bar_y = 215;
        fill_rect(fb, bar_x, bar_y, bar_w, 4, hdr_r0, hdr_g0, hdr_b0);
        draw_rect_outline(fb, bar_x, bar_y, bar_w, 4, th->frame_r, th->frame_g, th->frame_b);
        int fill_w = (max_frames > 0) ? ((bar_w - 2) * auto_frames) / max_frames : 0;
        if (fill_w > 0) {
            fill_rect(fb, bar_x + 1, bar_y + 1, fill_w, 2, th->accent_r, th->accent_g, th->accent_b);
        }
    } else {
        snprintf(status_buf, sizeof(status_buf), "DISC %d SELECTED - PRESS A OR TAP TO BOOT", sel);
        int sw_px = measure_text_ui(status_buf);
        draw_text_ui(fb, (FB_W - sw_px) / 2, 202, status_buf, th->accent_r, th->accent_g, th->accent_b, true);
    }

    const char *hint = "D-PAD / TOUCH: SELECT    A / START: BOOT";
    int hw = measure_text_ui(hint);
    draw_text_ui(fb, (FB_W - hw) / 2, 221, hint, th->muted_r, th->muted_g, th->muted_b, false);
}

/* =========================================================================
 * Persistent In-Game Bottom-Screen UI State
 * ========================================================================= */

typedef enum {
    BOTTOM_MODE_BOOTING = 0,
    BOTTOM_MODE_DISC    = 1,
    BOTTOM_MODE_LOADING = 2
} BottomUiMode;

static bool         sUiActive = false;
static int          sUiBootDisc = 1;
static BottomUiMode sUiMode = BOTTOM_MODE_BOOTING;
static int          sUiLastDisc = 1;
static int          sUiLoadDots = 0;
static bool         sUiShowFps = false;
static bool         sUiFpsValid = false;
static double       sUiLastFps = 0.0;
static int          sUiPort = 0;
static u64          sUiLastFrameTick = 0;
static u64          sUiLastTickCheck = 0;

static void draw_ingame_header(u8 *fb)
{
    const PalConfig *cfg = pal_get_config();
    const PalUiTheme *th = get_theme();

    u8 hdr_r0 = lerp_u8(th->bg_r0, th->frame_r, 1, 3);
    u8 hdr_g0 = lerp_u8(th->bg_g0, th->frame_g, 1, 3);
    u8 hdr_b0 = lerp_u8(th->bg_b0, th->frame_b, 1, 3);
    u8 hdr_r1 = lerp_u8(th->bg_r1, th->frame_r, 2, 5);
    u8 hdr_g1 = lerp_u8(th->bg_g1, th->frame_g, 2, 5);
    u8 hdr_b1 = lerp_u8(th->bg_b1, th->frame_b, 2, 5);
    u8 hdr_bd_r = lerp_u8(th->frame_r, th->accent_r, 1, 2);
    u8 hdr_bd_g = lerp_u8(th->frame_g, th->accent_g, 1, 2);
    u8 hdr_bd_b = lerp_u8(th->frame_b, th->accent_b, 1, 2);

    fill_rect_scanline(fb, 12, 12, FB_W - 24, 22, hdr_r0, hdr_g0, hdr_b0, hdr_r1, hdr_g1, hdr_b1);
    draw_rect_outline(fb, 12, 12, FB_W - 24, 22, hdr_bd_r, hdr_bd_g, hdr_bd_b);

    char left_buf[32];
    u8 sq_r = th->accent_r, sq_g = th->accent_g, sq_b = th->accent_b;
    u8 tx_r = th->text_r,   tx_g = th->text_g,   tx_b = th->text_b;

    if (sUiMode == BOTTOM_MODE_BOOTING) {
        snprintf(left_buf, sizeof(left_buf), "BOOTING DISC %d", sUiBootDisc);
    } else if (sUiMode == BOTTOM_MODE_LOADING) {
        static const char *const kDots[4] = { "", ".", "..", "..." };
        snprintf(left_buf, sizeof(left_buf), "LOADING%s", kDots[sUiLoadDots & 3]);
        sq_r = 225; sq_g = 235; sq_b = 125;
        tx_r = 235; tx_g = 245; tx_b = 150;
    } else {
        int d = ps1_cd_get_disc();
        if (d < 1 || d > 4) d = sUiBootDisc;
        sUiLastDisc = d;
        snprintf(left_buf, sizeof(left_buf), "DISC %d", d);
    }

    fill_rect(fb, 18, 19, 6, 8, sq_r, sq_g, sq_b);
    draw_text_ui(fb, 30, 17, left_buf, tx_r, tx_g, tx_b, true);

    if (sUiShowFps && sUiFpsValid) {
        char fps_buf[24];
        snprintf(fps_buf, sizeof(fps_buf), "%4.1f FPS", sUiLastFps);
        int target_fps = (cfg && cfg->target_fps > 0) ? cfg->target_fps : 30;
        u8 fr = 120, fg = 250, fb_c = 170;
        if (sUiLastFps < (double)target_fps * 0.35) {
            fr = 245; fg = 105; fb_c = 95;
        } else if (sUiLastFps < (double)target_fps * 0.77) {
            fr = 240; fg = 225; fb_c = 110;
        }
        int fw = measure_text_ui(fps_buf);
        draw_text_ui(fb, FB_W - 18 - fw, 17, fps_buf, fr, fg, fb_c, true);
    } else {
        const char *hdr_r = (cfg && cfg->title_short && cfg->title_short[0]) ? cfg->title_short : "PS1 RECOMP";
        int hdr_rw = measure_text_ui(hdr_r);
        draw_text_ui(fb, FB_W - 18 - hdr_rw, 17, hdr_r, th->muted_r, th->muted_g, th->muted_b, true);
    }
}

static void draw_ingame_port_button(u8 *fb, int port)
{
    const PalConfig *cfg = pal_get_config();
    if (!cfg || !cfg->enable_port_toggle) return;

    const PalUiTheme *th = get_theme();
    const int bx = 224;
    const int by = 184;
    const int bw = 84;
    const int bh = 42;

    if (port == 0) {
        u8 b0_r = lerp_u8(th->bg_r0, th->frame_r, 1, 3);
        u8 b0_g = lerp_u8(th->bg_g0, th->frame_g, 1, 3);
        u8 b0_b = lerp_u8(th->bg_b0, th->frame_b, 1, 3);
        u8 b1_r = lerp_u8(th->bg_r1, th->frame_r, 2, 5);
        u8 b1_g = lerp_u8(th->bg_g1, th->frame_g, 2, 5);
        u8 b1_b = lerp_u8(th->bg_b1, th->frame_b, 2, 5);

        fill_rect_scanline(fb, bx, by, bw, bh, b0_r, b0_g, b0_b, b1_r, b1_g, b1_b);
        draw_rect_outline(fb, bx, by, bw, bh, th->accent_r, th->accent_g, th->accent_b);
        draw_rect_outline(fb, bx + 1, by + 1, bw - 2, bh - 2, th->frame_r, th->frame_g, th->frame_b);
        fill_rect(fb, bx + 2, by + 2, 3, bh - 4, th->accent_r, th->accent_g, th->accent_b);
        fill_rect(fb, bx + 8, by + 18, bw - 14, 1, th->frame_r, th->frame_g, th->frame_b);

        const char *lbl = "CTRL PORT";
        int lw = measure_text_ui(lbl);
        draw_text_ui(fb, bx + 4 + (bw - 4 - lw) / 2, by + 4, lbl, th->muted_r, th->muted_g, th->muted_b, true);

        const char *val = "P1";
        int vw = measure_text_ui(val);
        draw_text_ui(fb, bx + 4 + (bw - 4 - vw) / 2, by + 23, val, th->text_r, th->text_g, th->text_b, true);
    } else {
        fill_rect_scanline(fb, bx, by, bw, bh, 52, 18, 16, 62, 22, 19);
        draw_rect_outline(fb, bx, by, bw, bh, 230, 100, 82);
        draw_rect_outline(fb, bx + 1, by + 1, bw - 2, bh - 2, 130, 48, 40);
        fill_rect(fb, bx + 2, by + 2, 3, bh - 4, 250, 120, 95);
        fill_rect(fb, bx + 8, by + 18, bw - 14, 1, 145, 58, 48);

        const char *lbl = "CTRL PORT";
        int lw = measure_text_ui(lbl);
        draw_text_ui(fb, bx + 4 + (bw - 4 - lw) / 2, by + 4, lbl, 235, 165, 150, true);

        const char *val = "P2";
        int vw = measure_text_ui(val);
        draw_text_ui(fb, bx + 4 + (bw - 4 - vw) / 2, by + 23, val, 255, 238, 228, true);
    }
}

static void draw_ingame_aspect_button(u8 *fb, int mode)
{
    const PalConfig *cfg = pal_get_config();
    if (!cfg || !cfg->enable_aspect_toggle) return;

    const PalUiTheme *th = get_theme();
    const int bx = 12;
    const int by = 184;
    const int bw = 84;
    const int bh = 42;

    u8 b0_r = lerp_u8(th->bg_r0, th->frame_r, 1, 3);
    u8 b0_g = lerp_u8(th->bg_g0, th->frame_g, 1, 3);
    u8 b0_b = lerp_u8(th->bg_b0, th->frame_b, 1, 3);
    u8 b1_r = lerp_u8(th->bg_r1, th->frame_r, 2, 5);
    u8 b1_g = lerp_u8(th->bg_g1, th->frame_g, 2, 5);
    u8 b1_b = lerp_u8(th->bg_b1, th->frame_b, 2, 5);

    fill_rect_scanline(fb, bx, by, bw, bh, b0_r, b0_g, b0_b, b1_r, b1_g, b1_b);
    draw_rect_outline(fb, bx, by, bw, bh, th->accent_r, th->accent_g, th->accent_b);
    draw_rect_outline(fb, bx + 1, by + 1, bw - 2, bh - 2, th->frame_r, th->frame_g, th->frame_b);
    fill_rect(fb, bx + 2, by + 2, 3, bh - 4, th->accent_r, th->accent_g, th->accent_b);
    fill_rect(fb, bx + 8, by + 18, bw - 14, 1, th->frame_r, th->frame_g, th->frame_b);

    const char *lbl = "DISPLAY";
    int lw = measure_text_ui(lbl);
    draw_text_ui(fb, bx + 4 + (bw - 4 - lw) / 2, by + 4, lbl, th->muted_r, th->muted_g, th->muted_b, true);

    const char *val = (mode == PAL_ASPECT_PILLAR43) ? "4:3" : "STRETCH";
    int vw = measure_text_ui(val);
    draw_text_ui(fb, bx + 4 + (bw - 4 - vw) / 2, by + 23, val, th->text_r, th->text_g, th->text_b, true);
}

static void draw_registered_widgets(u8 *fb)
{
    for (int i = 0; i < PAL_UI_MAX_WIDGETS; i++) {
        if (sWidgets[i].used && sWidgets[i].draw_cb) {
            sWidgets[i].draw_cb(fb, sWidgets[i].x, sWidgets[i].y, sWidgets[i].w, sWidgets[i].h, sWidgets[i].user_data);
        }
    }
}

static void draw_ingame_full_ui(void)
{
    u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!fb) return;

    draw_themed_background(fb, get_theme());
    draw_ingame_header(fb);
    draw_ingame_aspect_button(fb, pal_gfx_get_aspect_mode());
    draw_ingame_port_button(fb, sUiPort);
    draw_registered_widgets(fb);
    GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
}

int pal_ui_register_widget(int x, int y, int w, int h,
                           PalUiWidgetDrawFn draw_cb, PalUiWidgetTapFn tap_cb, void *user_data)
{
    for (int i = 0; i < PAL_UI_MAX_WIDGETS; i++) {
        if (!sWidgets[i].used) {
            sWidgets[i].used = true;
            sWidgets[i].x = x;
            sWidgets[i].y = y;
            sWidgets[i].w = w;
            sWidgets[i].h = h;
            sWidgets[i].draw_cb = draw_cb;
            sWidgets[i].tap_cb = tap_cb;
            sWidgets[i].user_data = user_data;
            return i;
        }
    }
    return -1;
}

void pal_ui_clear_widgets(void)
{
    memset(sWidgets, 0, sizeof(sWidgets));
}

void pal_ui_redraw_widgets(void)
{
    if (!sUiActive) return;
    u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!fb) return;
    draw_registered_widgets(fb);
    GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
}

int pal_ui_handle_touch(int tx, int ty)
{
    for (int i = 0; i < PAL_UI_MAX_WIDGETS; i++) {
        UiWidget *w = &sWidgets[i];
        if (!w->used) continue;
        if (tx >= w->x && tx < w->x + w->w && ty >= w->y && ty < w->y + w->h) {
            if (w->tap_cb) {
                w->tap_cb(tx, ty, w->user_data);
            }
            return 1;
        }
    }
    return 0;
}

void pal_bottom_draw_port_button(int port)
{
    sUiPort = port ? 1 : 0;
    if (!sUiActive) return;
    u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!fb) return;
    draw_ingame_port_button(fb, sUiPort);
    GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
}

void pal_bottom_draw_aspect_button(int mode)
{
    if (!sUiActive) return;
    u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!fb) return;
    draw_ingame_aspect_button(fb, mode);
    GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
}

void pal_bottom_ui_set_fps_visible(int show_fps)
{
    sUiShowFps = (show_fps != 0);
    if (!sUiActive) return;
    u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
    if (!fb) return;
    draw_ingame_header(fb);
    GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
}

void pal_bottom_ui_on_frame(double fps, int show_fps, int fps_valid)
{
    if (!sUiActive) return;
    sUiLastFrameTick = svcGetSystemTick();
    sUiShowFps = (show_fps != 0);

    int cur_disc = ps1_cd_get_disc();
    if (cur_disc < 1 || cur_disc > 4) cur_disc = sUiBootDisc;

    bool need_redraw = false;
    if (sUiMode != BOTTOM_MODE_DISC) {
        sUiMode = BOTTOM_MODE_DISC;
        sUiLoadDots = 0;
        need_redraw = true;
    }
    if (cur_disc != sUiLastDisc) {
        sUiLastDisc = cur_disc;
        need_redraw = true;
    }
    if (fps_valid) {
        sUiLastFps = fps;
        sUiFpsValid = true;
        if (sUiShowFps) {
            need_redraw = true;
        }
    }

    if (need_redraw) {
        u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        if (fb) {
            draw_ingame_header(fb);
            GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
        }
    }
}

void pal_bottom_ui_tick(void)
{
    if (!sUiActive || sUiMode == BOTTOM_MODE_BOOTING || sUiLastFrameTick == 0) {
        return;
    }
    u64 now = svcGetSystemTick();
    /* Throttle checks to ~12 Hz (~80ms) for near-zero overhead */
    const u64 kCheckStep = (u64)SYSCLOCK_ARM11 / 12ULL;
    if (now - sUiLastTickCheck < kCheckStep) {
        return;
    }
    sUiLastTickCheck = now;

    u64 elapsed_ms = ((now - sUiLastFrameTick) * 1000ULL) / (u64)SYSCLOCK_ARM11;
    if (elapsed_ms < 350ULL) {
        return;
    }

    int dots = (int)(((elapsed_ms - 350ULL) / 280ULL) & 3ULL);
    if (sUiMode != BOTTOM_MODE_LOADING || dots != sUiLoadDots) {
        sUiMode = BOTTOM_MODE_LOADING;
        sUiLoadDots = dots;
        u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        if (fb) {
            draw_ingame_header(fb);
            GSPGPU_FlushDataCache(fb, FB_W * FB_H * 3);
        }
    }
}

void pal_bottom_ui_shutdown(void)
{
    sUiActive = false;
    if (sCustomFontLoaded && PS1_HOOK(ui_free_font)) {
        PS1_HOOK(ui_free_font)();
    }
    sCustomFontLoaded = false;
}

static void init_custom_font(const char *disc_path)
{
    sCustomFontLoaded = false;
    if (PS1_HOOK(ui_load_font)) {
        sCustomFontLoaded = (PS1_HOOK(ui_load_font)(disc_path) != 0);
    }
}

int pal_disc_selector_run(void)
{
    const PalConfig *cfg = pal_get_config();
    int disc_count = (cfg && cfg->disc_count >= 1 && cfg->disc_count <= 4) ? cfg->disc_count : 1;
    int forced = (cfg && cfg->forced_boot_disc >= 1 && cfg->forced_boot_disc <= 4) ? cfg->forced_boot_disc : 0;

    if (forced > 0 || disc_count <= 1) {
        int sel = (forced > 0) ? forced : 1;
        char path[128];
        format_disc_path(path, sizeof(path), sel);
        init_custom_font(path);

        gfxSetDoubleBuffering(GFX_BOTTOM, false);
        sUiBootDisc = sel;
        sUiLastDisc = sel;
        sUiMode = BOTTOM_MODE_BOOTING;
        sUiLoadDots = 0;
        sUiShowFps = (cfg && cfg->fps_visible_default);
        sUiFpsValid = false;
        sUiPort = pal_pad_get_active_port();
        sUiLastFrameTick = 0;
        sUiLastTickCheck = 0;
        sUiActive = true;

        draw_ingame_full_ui();
        gspWaitForVBlank();
        return sel;
    }

    bool avail[4] = { false, false, false, false };
    int avail_count = 0;
    int first_avail = 1;
    char first_path[128] = { 0 };

    for (int i = 0; i < disc_count; i++) {
        char path[128];
        format_disc_path(path, sizeof(path), i + 1);
        FILE *f = fopen(path, "rb");
        if (f) {
            fclose(f);
            avail[i] = true;
            if (avail_count == 0) {
                first_avail = i + 1;
                snprintf(first_path, sizeof(first_path), "%s", path);
            }
            avail_count++;
        }
    }

    init_custom_font((avail_count > 0) ? first_path : NULL);

    int sel = first_avail;
    int max_frames  = (avail_count > 1) ? 300 : 120;
    int auto_frames = max_frames;
    bool timer_active = true;
    bool confirmed = false;
    u32 frame_cnt = 0;

    /* Drain any A/Start/B still held from Homebrew Launcher */
    for (int wait = 0; wait < 45 && aptMainLoop(); wait++) {
        hidScanInput();
        if (!(hidKeysHeld() & (KEY_A | KEY_START | KEY_B))) {
            break;
        }
        gspWaitForVBlank();
    }
    hidScanInput();

    int start_y = (disc_count >= 4) ? 40 : 44;
    int step_y  = (disc_count >= 4) ? 38 : 50;
    int card_h  = (disc_count >= 4) ? 34 : 42;

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();

        if (down & (KEY_A | KEY_START)) {
            confirmed = true;
            break;
        }
        if (down & (KEY_DUP | KEY_DLEFT | KEY_L)) {
            timer_active = false;
            if (avail_count > 1) {
                for (int step = 0; step < disc_count; step++) {
                    sel = ((sel - 2 + disc_count) % disc_count) + 1;
                    if (avail[sel - 1]) break;
                }
            } else {
                sel = ((sel - 2 + disc_count) % disc_count) + 1;
            }
        }
        if (down & (KEY_DDOWN | KEY_DRIGHT | KEY_R)) {
            timer_active = false;
            if (avail_count > 1) {
                for (int step = 0; step < disc_count; step++) {
                    sel = (sel % disc_count) + 1;
                    if (avail[sel - 1]) break;
                }
            } else {
                sel = (sel % disc_count) + 1;
            }
        }
        if (down & KEY_TOUCH) {
            touchPosition touch;
            hidTouchRead(&touch);
            int ty = touch.py;
            if (ty >= start_y && ty < start_y + disc_count * step_y) {
                int idx = (ty - start_y) / step_y;
                int local_y = (ty - start_y) % step_y;
                if (idx >= 0 && idx < disc_count && local_y < card_h) {
                    int picked = idx + 1;
                    if (avail[picked - 1] || avail_count == 0) {
                        if (sel == picked && !timer_active) {
                            confirmed = true;
                            break;
                        }
                        sel = picked;
                        timer_active = false;
                    }
                }
            } else if (ty >= 196) {
                confirmed = true;
                break;
            }
        }

        if (timer_active && --auto_frames <= 0) {
            break;
        }

        u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
        if (fb) {
            render_disc_ui(fb, disc_count, sel, avail, timer_active, auto_frames, max_frames, frame_cnt, false);
        }
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
        frame_cnt++;
    }

    /* Brief confirmation flash (~120ms) */
    if (confirmed) {
        for (int f = 0; f < 7 && aptMainLoop(); f++) {
            u8 *fb = gfxGetFramebuffer(GFX_BOTTOM, GFX_LEFT, NULL, NULL);
            if (fb) {
                render_disc_ui(fb, disc_count, sel, avail, false, 0, max_frames, (u32)f, true);
            }
            gfxFlushBuffers();
            gfxSwapBuffers();
            gspWaitForVBlank();
        }
    }

    gfxSetDoubleBuffering(GFX_BOTTOM, false);
    sUiBootDisc = sel;
    sUiLastDisc = sel;
    sUiMode = BOTTOM_MODE_BOOTING;
    sUiLoadDots = 0;
    sUiShowFps = (cfg && cfg->fps_visible_default);
    sUiFpsValid = false;
    sUiPort = pal_pad_get_active_port();
    sUiLastFrameTick = 0;
    sUiLastTickCheck = 0;
    sUiActive = true;

    draw_ingame_full_ui();
    gspWaitForVBlank();

    return sel;
}
