/*
 * Universal Runner Game Picker + OTA Update UI (BUILD_MODE=runner / PS1_SPLIT_RUNNER).
 * Scans sdmc:/psx2ctr/<game_id>/game.p2c (and optional hooks.p2c),
 * displays Runner version, ABI, and hooks status, and provides an on-demand
 * cryptographic OTA updater (manual [Y] / touch — never auto-connects on boot).
 */

#ifdef PS1_SPLIT_RUNNER

#include <3ds.h>
#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "p2c_format.h"
#include "ps1_abi.h"
#include "ps1_hooks_internal.h"
#include "pal_loader.h"
#include "pal_ota.h"
#include "pal_3ds.h"

#define PICKER_ROOT_DIR  "sdmc:/psx2ctr"
#define PICKER_MAX_GAMES 32

typedef struct {
    char game_id[32];
    char dir_name[64];
    char game_path[256];
    char hooks_path[256];
    char hooks_ver[32];
    char ota_repo[128];
    u16  abi_major;
    u16  abi_minor;
    u32  file_size;
    u32  exe_count;
    bool has_hooks;
    bool abi_ok;
} PickerEntry;

static int cmp_picker_entry(const void *a, const void *b) {
    const PickerEntry *pa = (const PickerEntry *)a;
    const PickerEntry *pb = (const PickerEntry *)b;
    return strcmp(pa->game_id, pb->game_id);
}

static bool probe_game_entry(const char *dir_name, PickerEntry *out) {
    memset(out, 0, sizeof(*out));
    snprintf(out->dir_name, sizeof(out->dir_name), "%.63s", dir_name);
    snprintf(out->game_path, sizeof(out->game_path), "%s/%.63s/game.p2c", PICKER_ROOT_DIR, dir_name);
    snprintf(out->hooks_path, sizeof(out->hooks_path), "%s/%.63s/hooks.p2c", PICKER_ROOT_DIR, dir_name);

    FILE *fp = fopen(out->game_path, "rb");
    if (!fp) return false;

    P2cFileHeader hdr;
    size_t rd = fread(&hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (rd != sizeof(hdr) || hdr.magic != P2C_FILE_MAGIC) {
        return false;
    }

    if (hdr.game_id[0] != '\0') {
        snprintf(out->game_id, sizeof(out->game_id), "%.15s", hdr.game_id);
    } else {
        snprintf(out->game_id, sizeof(out->game_id), "%.31s", dir_name);
    }
    out->abi_major = hdr.abi_major;
    out->abi_minor = hdr.abi_minor;
    out->file_size = hdr.total_file_size;
    out->exe_count = hdr.exe_count;
    out->abi_ok    = (hdr.abi_major == PS1_ABI_MAJOR && hdr.abi_minor <= PS1_ABI_MINOR);

    FILE *hfp = fopen(out->hooks_path, "rb");
    if (hfp) {
        out->has_hooks = true;
        fclose(hfp);
    } else {
        out->hooks_path[0] = '\0';
    }

    pal_ota_read_game_meta(dir_name,
                           out->hooks_ver, sizeof(out->hooks_ver),
                           out->ota_repo, sizeof(out->ota_repo));
    return true;
}

static int scan_games(PickerEntry *entries, int max_entries) {
    mkdir(PICKER_ROOT_DIR, 0777);
    DIR *dir = opendir(PICKER_ROOT_DIR);
    if (!dir) return 0;

    int count = 0;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL && count < max_entries) {
        if (de->d_name[0] == '.') continue;
        if (probe_game_entry(de->d_name, &entries[count])) {
            count++;
        }
    }
    closedir(dir);

    if (count > 1) {
        qsort(entries, (size_t)count, sizeof(PickerEntry), cmp_picker_entry);
    }
    return count;
}

/* ============================================================================
 * Picker & OTA UI Rendering (Top + Bottom Consoles)
 * ============================================================================ */

static void draw_picker(PrintConsole *top_con, PrintConsole *bot_con,
                        const PickerEntry *entries, int count, int sel,
                        int auto_frames, const PalLoaderEnv *env,
                        const char *status_msg) {
    consoleSelect(top_con);
    consoleClear();
    printf("\x1b[36m=== PSX2CTR Runner v%s (ABI v%u.%u) ===\x1b[0m\n",
           pal_ota_get_runner_version(),
           (unsigned)PS1_ABI_MAJOR, (unsigned)PS1_ABI_MINOR);
    printf("MEM: %luMB | %s | %s | %s\n",
           (unsigned long)(env->app_mem_size / (1024u * 1024u)),
           env->is_luma ? "Luma3DS" : "Citra/Emu",
           env->can_map_alias ? "RX-Alias" : "InPlace",
           envIsHomebrew() ? "3DSX" : "CIA");
    printf("------------------------------------------------\n");

    if (count == 0) {
        printf("\x1b[33mNo games found!\x1b[0m\n\n");
        printf("Place your user-built payload at:\n");
        printf("  sdmc:/psx2ctr/<game_id>/game.p2c\n");
        printf("Optional OTA hooks override:\n");
        printf("  sdmc:/psx2ctr/<game_id>/hooks.p2c\n\n");
        printf("[Y] Check for Runner Updates   [START] Exit\n");
    } else {
        for (int i = 0; i < count; i++) {
            const PickerEntry *e = &entries[i];
            double mb = (double)e->file_size / (1024.0 * 1024.0);
            char htag[24];
            if (e->has_hooks && e->hooks_ver[0]) {
                snprintf(htag, sizeof(htag), "[hooks v%.12s]", e->hooks_ver);
            } else if (e->has_hooks) {
                snprintf(htag, sizeof(htag), "[hooks]");
            } else {
                snprintf(htag, sizeof(htag), "[no hooks]");
            }
            printf("%s %-10s %4.1fMB ABI%u.%u %s %s\n",
                   (i == sel) ? "\x1b[32m>\x1b[0m" : " ",
                   e->game_id,
                   mb,
                   (unsigned)e->abi_major, (unsigned)e->abi_minor,
                   e->abi_ok ? "\x1b[32mOK\x1b[0m" : "\x1b[31mNO\x1b[0m",
                   htag);
        }

        printf("------------------------------------------------\n");
        if (auto_frames > 0) {
            printf("Auto-launching '%s' in %.1fs...\n",
                   entries[sel].game_id, (double)auto_frames / 60.0);
            printf("[A] Launch  [B] Cancel  [Y] Update  [START] Exit\n");
        } else {
            printf("[UP/DN] Pick  [A] Launch  [Y] Update  [START] Exit\n");
        }
    }

    if (status_msg && status_msg[0]) {
        printf("\n\x1b[33m%s\x1b[0m\n", status_msg);
    }

    consoleSelect(bot_con);
    consoleClear();
    printf("\n\n");
    printf("  +----------------------------------+\n");
    printf("  |                                  |\n");
    printf("  |      \x1b[36m[Y]  CHECK FOR UPDATES\x1b[0m      |\n");
    printf("  |        (or tap here)             |\n");
    printf("  |                                  |\n");
    printf("  +----------------------------------+\n\n");
    printf("  Runner : v%s (%s)\n",
           pal_ota_get_runner_version(),
           envIsHomebrew() ? ".3dsx" : ".cia");
    if (count > 0) {
        const PickerEntry *e = &entries[sel];
        printf("  Game   : %s\n", e->game_id);
        printf("  Hooks  : %s%s\n",
               e->has_hooks ? "installed " : "none",
               (e->has_hooks && e->hooks_ver[0]) ? e->hooks_ver : "");
        if (e->ota_repo[0]) {
            printf("  Repo   : %.26s\n", e->ota_repo);
        }
    }
    printf("\n  Offline boot is instant; Wi-Fi is\n");
    printf("  only initialized inside Updates.\n");

    consoleSelect(top_con);
}

typedef struct {
    PrintConsole *bot_con;
    const char   *title;
    u64           last_draw_tick;
    const char   *last_stage;
} OtaUiProgressCtx;

static bool ota_progress_cb(const char *stage, uint32_t done, uint32_t total, void *user) {
    OtaUiProgressCtx *ui = (OtaUiProgressCtx *)user;

    hidScanInput();
    if (!aptMainLoop() || (hidKeysDown() & KEY_B)) {
        return false;
    }

    u64 now = svcGetSystemTick();
    bool stage_changed = (!ui->last_stage || strcmp(ui->last_stage, stage) != 0);
    if (!stage_changed && total > 0 && done < total &&
        (now - ui->last_draw_tick) < (SYSCLOCK_ARM11 / 12ULL)) {
        return true;
    }
    ui->last_draw_tick = now;
    ui->last_stage = stage;

    consoleSelect(ui->bot_con);
    consoleClear();
    printf("\n  \x1b[36m%s\x1b[0m\n", ui->title);
    printf("  ----------------------------------\n\n");
    printf("  Status: %s\n\n", stage);

    if (total > 0) {
        uint32_t pct = (uint32_t)(((uint64_t)done * 100ULL) / (uint64_t)total);
        if (pct > 100) pct = 100;
        int filled = (int)(pct * 24u / 100u);
        printf("  [");
        for (int i = 0; i < 24; i++) putchar(i < filled ? '#' : '.');
        printf("] %3lu%%\n", (unsigned long)pct);
        printf("  %lu / %lu KB\n",
               (unsigned long)(done / 1024u),
               (unsigned long)(total / 1024u));
    } else if (done > 0) {
        printf("  Transferred: %lu KB\n", (unsigned long)(done / 1024u));
    } else {
        printf("  Please wait...\n");
    }

    printf("\n  Press [B] to cancel.\n");
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();
    return true;
}

/*
 * Interactive OTA Update menu.
 * Returns:
 *   0 = return to game picker (rescan games)
 *   1 = exit runner (e.g. .3dsx updated and user chose to exit/relaunch)
 */
static int run_ota_menu(PrintConsole *top_con, PrintConsole *bot_con,
                        const char *argv0, const PickerEntry *selected_game,
                        char *status_out, size_t status_cap) {
    char err[192] = { 0 };
    consoleSelect(bot_con);
    consoleClear();
    printf("\n  Initializing Wi-Fi / SOC...\n");
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();

    if (!pal_ota_session_begin(err, sizeof(err))) {
        snprintf(status_out, status_cap, "OTA init failed: %s", err);
        return 0;
    }

    char last_msg[192] = "Select an update action below.";
    bool last_ok = true;
    bool cia_needs_relaunch = false;
    bool dsx_needs_relaunch = false;
    bool redraw = true;
    int exit_code = 0;

    while (aptMainLoop()) {
        if (redraw) {
            consoleSelect(top_con);
            consoleClear();
            printf("\x1b[36m=== PSX2CTR OTA Updater (Ed25519+SHA256) ===\x1b[0m\n");
            printf("Runner : v%s (ABI v%u.%u, %s)\n",
                   pal_ota_get_runner_version(),
                   (unsigned)PS1_ABI_MAJOR, (unsigned)PS1_ABI_MINOR,
                   envIsHomebrew() ? "3DSX" : "CIA");
            if (selected_game) {
                printf("Game   : %s (hooks: %s%s)\n",
                       selected_game->game_id,
                       selected_game->has_hooks ? "yes " : "none",
                       selected_game->hooks_ver);
            }
            printf("------------------------------------------------\n");
            printf("Result:\n  %s%s\x1b[0m\n",
                   last_ok ? "\x1b[32m" : "\x1b[31m", last_msg);

            consoleSelect(bot_con);
            consoleClear();
            printf("\n");
            if (cia_needs_relaunch) {
                printf("  \x1b[32mRunner CIA installed!\x1b[0m\n\n");
                printf("  [A] Relaunch Runner now\n");
                printf("  [B] Back to Game Picker\n");
            } else if (dsx_needs_relaunch) {
                printf("  \x1b[32mRunner .3dsx updated!\x1b[0m\n\n");
                printf("  [START] Exit to Homebrew Launcher\n");
                printf("  [B]     Back to Game Picker\n");
            } else {
                printf("  +----------------------------------+\n");
                printf("  |  [A] Update Runner (%s)        |\n",
                       envIsHomebrew() ? ".3dsx" : ".cia ");
                printf("  +----------------------------------+\n\n");
                if (selected_game) {
                    printf("  +----------------------------------+\n");
                    printf("  |  [X] Update %-10s hooks.p2c |\n", selected_game->game_id);
                    printf("  +----------------------------------+\n\n");
                }
                printf("  +----------------------------------+\n");
                printf("  |  [B] Back to Game Picker         |\n");
                printf("  +----------------------------------+\n");
            }
            consoleSelect(top_con);
            redraw = false;
        }

        hidScanInput();
        u32 down = hidKeysDown();
        touchPosition tp;
        bool tapped_runner = false;
        bool tapped_hooks  = false;
        bool tapped_back   = false;
        if (down & KEY_TOUCH) {
            hidTouchRead(&tp);
            if (!cia_needs_relaunch && !dsx_needs_relaunch) {
                if (tp.py >= 8 && tp.py <= 56) tapped_runner = true;
                else if (selected_game && tp.py >= 64 && tp.py <= 112) tapped_hooks = true;
                else if (tp.py >= 120 && tp.py <= 176) tapped_back = true;
            }
        }

        if (cia_needs_relaunch) {
            if (down & KEY_A) {
                pal_ota_session_end();
                if (!pal_ota_relaunch_self_cia(last_msg, sizeof(last_msg))) {
                    last_ok = false;
                    cia_needs_relaunch = false;
                    redraw = true;
                    if (!pal_ota_session_begin(err, sizeof(err))) break;
                } else {
                    return 1;
                }
            } else if (down & KEY_B) {
                break;
            }
        } else if (dsx_needs_relaunch) {
            if (down & KEY_START) {
                exit_code = 1;
                break;
            } else if (down & KEY_B) {
                break;
            }
        } else {
            if ((down & KEY_B) || tapped_back) {
                break;
            } else if ((down & KEY_A) || tapped_runner) {
                OtaUiProgressCtx pui = { bot_con, "Updating Runner...", 0, NULL };
                PalOtaResult r = pal_ota_update_runner(argv0, ota_progress_cb, &pui,
                                                       last_msg, sizeof(last_msg));
                last_ok = (r != PAL_OTA_RES_ERROR);
                if (r == PAL_OTA_RES_UPDATED_CIA) cia_needs_relaunch = true;
                if (r == PAL_OTA_RES_UPDATED_3DSX) dsx_needs_relaunch = true;
                snprintf(status_out, status_cap, "%s", last_msg);
                redraw = true;
            } else if (selected_game && ((down & KEY_X) || tapped_hooks)) {
                OtaUiProgressCtx pui = { bot_con, "Updating hooks.p2c...", 0, NULL };
                PalOtaResult r = pal_ota_update_hooks(selected_game->game_id,
                                                      selected_game->dir_name,
                                                      ota_progress_cb, &pui,
                                                      last_msg, sizeof(last_msg));
                last_ok = (r != PAL_OTA_RES_ERROR);
                snprintf(status_out, status_cap, "%s", last_msg);
                redraw = true;
            }
        }

        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    pal_ota_session_end();
    return exit_code;
}

/* ============================================================================
 * Main Picker Entry Point
 * ============================================================================ */

int pal_runner_select_and_load_game(int argc, char **argv) {
    const char *argv0 = (argc > 0 && argv && argv[0]) ? argv[0] : NULL;

    PalLoaderEnv env;
    pal_loader_init(&env);

    PrintConsole top_con, bot_con;
    consoleInit(GFX_TOP, &top_con);
    consoleInit(GFX_BOTTOM, &bot_con);
    consoleSelect(&top_con);

    static PickerEntry entries[PICKER_MAX_GAMES];
    int count = scan_games(entries, PICKER_MAX_GAMES);
    int sel = 0;
    int auto_frames = (count == 1 && entries[0].abi_ok) ? 60 : 0; /* ~1.0s auto-boot if single game */
    bool launch = false;
    bool redraw = true;
    char status_msg[192] = { 0 };

    while (aptMainLoop()) {
        hidScanInput();
        u32 down = hidKeysDown();

        bool open_ota = (down & KEY_Y) != 0;
        if (down & KEY_TOUCH) {
            touchPosition tp;
            hidTouchRead(&tp);
            if (tp.py >= 16 && tp.py <= 112) {
                open_ota = true;
            }
        }

        if (down & KEY_START) {
            return -1;
        }
        if (open_ota) {
            auto_frames = 0;
            const PickerEntry *cur = (count > 0) ? &entries[sel] : NULL;
            int ota_rc = run_ota_menu(&top_con, &bot_con, argv0, cur,
                                      status_msg, sizeof(status_msg));
            if (ota_rc != 0) {
                return -1;
            }
            /* Rescan games so updated hooks.p2c / version is immediately reflected */
            count = scan_games(entries, PICKER_MAX_GAMES);
            if (sel >= count) sel = (count > 0) ? (count - 1) : 0;
            redraw = true;
        } else if (count > 0) {
            if (down & KEY_UP) {
                sel = (sel - 1 + count) % count;
                auto_frames = 0;
                redraw = true;
            } else if (down & KEY_DOWN) {
                sel = (sel + 1) % count;
                auto_frames = 0;
                redraw = true;
            } else if (down & KEY_B) {
                if (auto_frames > 0) {
                    auto_frames = 0;
                    redraw = true;
                }
            } else if (down & KEY_A) {
                if (entries[sel].abi_ok) {
                    launch = true;
                    break;
                }
            }
        }

        if (auto_frames > 0) {
            auto_frames--;
            if ((auto_frames % 15) == 0) redraw = true;
            if (auto_frames == 0) {
                launch = true;
                break;
            }
        }

        if (redraw) {
            draw_picker(&top_con, &bot_con, entries, count, sel, auto_frames, &env, status_msg);
            redraw = false;
        }

        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    if (!launch || count == 0) {
        return -1;
    }

    consoleSelect(&top_con);
    const PickerEntry *pick = &entries[sel];
    printf("\nLoading %s (%.2f MB)...\n",
           pick->game_path, (double)pick->file_size / (1024.0 * 1024.0));
    if (pick->has_hooks) {
        printf("Applying hooks: %s\n", pick->hooks_path);
    }
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();

    char err[192] = { 0 };
    int rc = ps1_module_host_load_game(pick->game_path,
                                       pick->has_hooks ? pick->hooks_path : NULL,
                                       err, sizeof(err));
    if (rc != 0) {
        printf("\x1b[31mLOAD FAILED (rc=%d):\x1b[0m\n  %s\n\n", rc, err);
        printf("Press START to exit.\n");
        while (aptMainLoop()) {
            hidScanInput();
            if (hidKeysDown() & KEY_START) break;
            gfxFlushBuffers();
            gfxSwapBuffers();
            gspWaitForVBlank();
        }
        return rc;
    }

    u32 dir_bl = 0, ven = 0, det = 0;
    bool has_hooks = false;
    ps1_module_host_get_stats(&dir_bl, &ven, &det, &has_hooks);
    printf("\x1b[32mLoaded OK!\x1b[0m dirBL=%lu ven=%lu detours=%lu hooks=%d\n",
           (unsigned long)dir_bl, (unsigned long)ven,
           (unsigned long)det, has_hooks ? 1 : 0);
    gfxFlushBuffers();
    gfxSwapBuffers();
    gspWaitForVBlank();

    /* Reset GFX completely so top/bottom screens return to fresh BGR8 double-buffered state
     * (consoleInit switches screens to RGB565 single-buffered). */
    gfxExit();
    gfxInitDefault();
    return 0;
}

#endif /* PS1_SPLIT_RUNNER */
