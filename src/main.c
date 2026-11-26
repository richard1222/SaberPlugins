/* SaberPlugins - SPRX plugin manager for PS3 by Richard (Saber).
 *
 * Lists every .sprx under /dev_hdd0/plugins and /dev_hdd0/tmp,
 * shows whether it is enabled in Cobra's boot_plugins.txt, and
 * toggles it by editing that file - always after a verified,
 * timestamped backup, always via temp-file + rename + readback
 * verify. It NEVER deletes a .sprx. Backups can be restored from
 * inside the app.
 *
 * Rendering/input: Neon Lounge's display stack and ui.c primitives
 * via the Controller Tester skeleton (proven on this console). All
 * config logic lives in plugcore.c and is host-tested.
 */
#define _POSIX_C_SOURCE 200809L
#include <SDL.h>
#include <io/pad.h>
#include <sysutil/sysutil.h>
#include <sys/stat.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "display.h"
#include "ui.h"
#include "plugcore.h"
#include "runtime_ps3.h"
#include "version.h"

#define ASSETS "/dev_hdd0/game/SPLG00001/USRDIR/"
#define BOOT_CFG "/dev_hdd0/boot_plugins.txt"
#define NOCOBRA_CFG "/dev_hdd0/boot_plugins_nocobra.txt"
#define USRDIR_BACKUPS ASSETS "backups"
#define HDD_BACKUPS "/dev_hdd0/saberplugins-backups"

#define MAX_PLUGINS 256
#define MAX_BACKUPS 64
#define VISIBLE_ROWS 11

#define COL_BG        0x0a0c10
#define COL_PANEL     0x171c26
#define COL_PANEL2    0x11151c
#define COL_EDGE      0x2e3646
#define COL_TEXT      0xe9eef5
#define COL_DIM       0x8b96a5
#define COL_FAINT     0x565f6d
#define COL_ACCENT    0x58a6ff
#define COL_GREEN     0x51d88a
#define COL_AMBER     0xffb84d
#define COL_AMBER_BG  0x2c2110
#define COL_RED       0xff6b6b
#define COL_SEL       0x1d2735

/* button bits in padData field order (same mapping as Controller Tester) */
enum {
    B_SELECT, B_L3, B_START, B_UP, B_RIGHT, B_DOWN, B_LEFT,
    B_L2, B_R2, B_L1, B_R1, B_TRIANGLE, B_CIRCLE, B_CROSS, B_SQUARE, B_R3
};
#define BIT(b) (1u << (b))

typedef struct {
    char path[512];
    unsigned long long size;
    int in_boot;
    int in_nocobra;
} Plugin;

typedef struct {
    char name[160];      /* file name, e.g. boot_plugins.txt.bak-20261126-150000 */
    char full[700];
    int from_hdd;
    unsigned long long size;
} Backup;

static FILE *g_log;
static Plugin g_plugins[MAX_PLUGINS];
static int g_nplugins, g_scan_truncated;
static Backup g_backups[MAX_BACKUPS];
static int g_nbackups;
static SpConfig g_boot, g_nocobra;
static int g_boot_existed;

static int g_sel, g_scroll;
static int g_bsel, g_bscroll;
static int g_pending_plugin = -1;
static int g_pending_backup = -1;
/* restore-preview cache: filled once when the confirm screen opens,
 * so the draw loop never does file I/O per frame */
static int g_rp_valid, g_rp_count;
static char g_rp_entries[5][220];

enum { VIEW_LIST, VIEW_CONFIRM_TOGGLE, VIEW_BACKUPS, VIEW_CONFIRM_RESTORE, VIEW_MESSAGE } g_view;
static char g_msg1[200], g_msg2[200], g_msg3[200];
static int g_msg_return; /* view to return to from VIEW_MESSAGE */

static void sp_logf(const char *fmt, ...) {
    char line[512];
    va_list ap;
    if (!g_log) return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    fputs(line, g_log);
    fputc('\n', g_log);
    fflush(g_log);
}

/* ---------------- scanning ---------------- */

static int cmp_plugin(const void *a, const void *b) {
    return strcmp(((const Plugin *)a)->path, ((const Plugin *)b)->path);
}

static void add_plugin(const char *path, unsigned long long size) {
    int i;
    for (i = 0; i < g_nplugins; i++)
        if (strcmp(g_plugins[i].path, path) == 0) return; /* dedupe */
    if (g_nplugins >= MAX_PLUGINS) { g_scan_truncated = 1; return; }
    snprintf(g_plugins[g_nplugins].path, sizeof(g_plugins[0].path), "%s", path);
    g_plugins[g_nplugins].size = size;
    g_plugins[g_nplugins].in_boot = 0;
    g_plugins[g_nplugins].in_nocobra = 0;
    g_nplugins++;
}

static void scan_dir(const char *dir, int depth, int maxdepth) {
    DIR *d = opendir(dir);
    struct dirent *e;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        char full[512];
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        if (snprintf(full, sizeof(full), "%s/%s", dir, e->d_name) >= (int)sizeof(full))
            continue; /* overlong path: skip safely */
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < maxdepth) scan_dir(full, depth + 1, maxdepth);
        } else if (S_ISREG(st.st_mode) && sp_is_sprx_name(e->d_name)) {
            add_plugin(full, (unsigned long long)st.st_size);
        }
    }
    closedir(d);
}

static void refresh_flags(void) {
    int i;
    for (i = 0; i < g_nplugins; i++) {
        g_plugins[i].in_boot = sp_config_contains(&g_boot, g_plugins[i].path);
        g_plugins[i].in_nocobra = sp_config_contains(&g_nocobra, g_plugins[i].path);
    }
}

static void rescan(void) {
    g_nplugins = 0;
    g_scan_truncated = 0;
    scan_dir("/dev_hdd0/plugins", 0, 2);
    scan_dir("/dev_hdd0/tmp", 0, 1);
    qsort(g_plugins, (size_t)g_nplugins, sizeof(Plugin), cmp_plugin);
    refresh_flags();
    if (g_sel >= g_nplugins) g_sel = g_nplugins ? g_nplugins - 1 : 0;
    sp_logf("scan: %d plugins, %d enabled in boot_plugins.txt",
            g_nplugins, sp_config_entry_count(&g_boot));
}

static void reload_configs(void) {
    sp_config_free(&g_boot);
    sp_config_free(&g_nocobra);
    sp_config_load(BOOT_CFG, &g_boot, &g_boot_existed);
    sp_config_load(NOCOBRA_CFG, &g_nocobra, NULL);
    refresh_flags();
}

static void load_backups(void) {
    static const char *dirs[2] = { USRDIR_BACKUPS, HDD_BACKUPS };
    int k;
    g_nbackups = 0;
    for (k = 0; k < 2; k++) {
        DIR *d = opendir(dirs[k]);
        struct dirent *e;
        if (!d) continue;
        while ((e = readdir(d)) != NULL) {
            struct stat st;
            Backup *b;
            if (strncmp(e->d_name, "boot_plugins.txt.bak-", 21) != 0) continue;
            if (g_nbackups >= MAX_BACKUPS) break;
            b = &g_backups[g_nbackups];
            snprintf(b->full, sizeof(b->full), "%s/%s", dirs[k], e->d_name);
            if (stat(b->full, &st) != 0) continue;
            snprintf(b->name, sizeof(b->name), "%s", e->d_name);
            b->from_hdd = (k == 1);
            b->size = (unsigned long long)st.st_size;
            g_nbackups++;
        }
        closedir(d);
    }
    /* newest first: timestamped names sort lexicographically */
    {
        int i, j;
        for (i = 0; i < g_nbackups; i++)
            for (j = i + 1; j < g_nbackups; j++)
                if (strcmp(g_backups[j].name, g_backups[i].name) > 0) {
                    Backup t = g_backups[i];
                    g_backups[i] = g_backups[j];
                    g_backups[j] = t;
                }
    }
    if (g_bsel >= g_nbackups) g_bsel = g_nbackups ? g_nbackups - 1 : 0;
}

/* ---------------- actions ---------------- */

static void make_stamp(char *buf, size_t cap) {
    time_t t = time(NULL);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(buf, cap, "%Y%m%d-%H%M%S", &tmv);
}

static void show_message(int ret, const char *l1, const char *l2, const char *l3) {
    snprintf(g_msg1, sizeof(g_msg1), "%s", l1 ? l1 : "");
    snprintf(g_msg2, sizeof(g_msg2), "%s", l2 ? l2 : "");
    snprintf(g_msg3, sizeof(g_msg3), "%s", l3 ? l3 : "");
    g_msg_return = ret;
    g_view = VIEW_MESSAGE;
}

/* Back up the given config bytes to BOTH backup locations.
 * Returns 0 only when both verified copies are on disk. */
static int backup_both(const SpConfig *cfg, const char *stamp, char *stamp_out, size_t cap) {
    char p1[700], p2[700];
    if (sp_backup_write(USRDIR_BACKUPS, "boot_plugins.txt", stamp, cfg, p1, sizeof(p1)) != 0) {
        sp_logf("backup to USRDIR failed");
        return -1;
    }
    if (sp_backup_write(HDD_BACKUPS, "boot_plugins.txt", stamp, cfg, p2, sizeof(p2)) != 0) {
        sp_logf("backup to HDD dir failed");
        return -1;
    }
    sp_logf("backups saved: %s | %s", p1, p2);
    if (stamp_out) snprintf(stamp_out, cap, "%s", stamp);
    return 0;
}

static void do_toggle(int idx) {
    Plugin *pl;
    SpConfig disk, edited;
    char stamp[32], stamp_kept[32], err[128], line[220];
    int enabling, rc;
    if (idx < 0 || idx >= g_nplugins) return;
    pl = &g_plugins[idx];
    enabling = !pl->in_boot;

    /* Always work from the bytes on disk right now, never from a
     * possibly stale in-memory copy. Cross-check with stat(): if the
     * file exists but could not be opened, treating it as empty and
     * overwriting it later would lose entries - fail closed. */
    {
        struct stat st;
        int existed = 0;
        disk.data = NULL; disk.len = 0;
        rc = sp_config_load(BOOT_CFG, &disk, &existed);
        if (rc != 0 || (stat(BOOT_CFG, &st) == 0 && !existed)) {
            show_message(VIEW_LIST, "Could not read boot_plugins.txt.", "No change was made.", "");
            sp_config_free(&disk);
            return;
        }
    }
    if (sp_config_validate(&disk, err, sizeof(err)) != 0) {
        sp_logf("config failed validation: %s", err);
        show_message(VIEW_LIST, "boot_plugins.txt failed a sanity check:",
                     err, "Not editing it. No change was made.");
        sp_config_free(&disk);
        return;
    }
    /* 1) verified backup of the current config, BEFORE any edit. */
    make_stamp(stamp, sizeof(stamp));
    if (backup_both(&disk, stamp, stamp_kept, sizeof(stamp_kept)) != 0) {
        show_message(VIEW_LIST, "Backup failed - no change was made.",
                     "A verified backup is required before any edit.", "");
        sp_config_free(&disk);
        return;
    }
    /* 2) build the edited config. */
    edited.data = NULL; edited.len = 0;
    if (enabling) rc = sp_config_add(&disk, pl->path, &edited, NULL);
    else rc = sp_config_remove(&disk, pl->path, &edited, NULL);
    if (rc != 0) {
        show_message(VIEW_LIST, "Could not build the edited config.", "No change was made.", "");
        sp_config_free(&disk);
        return;
    }
    /* 3) atomic write + readback verify. */
    if (sp_write_atomic_verify(BOOT_CFG, edited.data, edited.len) != 0) {
        sp_logf("toggle write failed for %s - restoring backup", pl->path);
        /* Try to put the pre-edit bytes back. */
        if (sp_write_atomic_verify(BOOT_CFG, disk.data, disk.len) == 0)
            show_message(VIEW_LIST, "Write failed - original config restored",
                         "from the backup just taken. No change was made.", "");
        else
            show_message(VIEW_LIST, "WRITE FAILED and restore failed!",
                         "Restore manually from the backups screen.", stamp_kept);
        sp_config_free(&edited);
        sp_config_free(&disk);
        reload_configs();
        return;
    }
    sp_logf("%s %s (backup %s)", enabling ? "ENABLED" : "DISABLED", pl->path, stamp_kept);
    snprintf(line, sizeof(line), "%s is now %s.",
             pl->path, enabling ? "ENABLED" : "DISABLED");
    show_message(VIEW_LIST, line, "It takes effect on the next reboot.",
                 "Backup saved before the change.");
    sp_config_free(&edited);
    sp_config_free(&disk);
    reload_configs();
}

static void do_restore(int bidx) {
    Backup *b;
    SpConfig bak, disk;
    char stamp[32], line[220];
    if (bidx < 0 || bidx >= g_nbackups) return;
    b = &g_backups[bidx];
    bak.data = NULL; bak.len = 0;
    if (sp_backup_load(b->full, &bak) != 0) {
        show_message(VIEW_BACKUPS, "That backup is damaged or invalid.",
                     "Refusing to restore it. No change was made.", "");
        return;
    }
    /* Snapshot the current config first, so a restore is itself
     * undoable. Same stat() cross-check as do_toggle: a config that
     * exists but cannot be opened must not be treated as empty. */
    {
        struct stat st;
        int existed = 0, rc;
        disk.data = NULL; disk.len = 0;
        rc = sp_config_load(BOOT_CFG, &disk, &existed);
        if (rc != 0 || (stat(BOOT_CFG, &st) == 0 && !existed)) {
            show_message(VIEW_BACKUPS, "Could not read the current config.", "No change was made.", "");
            sp_config_free(&bak);
            sp_config_free(&disk);
            return;
        }
    }
    make_stamp(stamp, sizeof(stamp));
    if (backup_both(&disk, stamp, NULL, 0) != 0) {
        show_message(VIEW_BACKUPS, "Backup of current config failed.",
                     "Restore aborted. No change was made.", "");
        sp_config_free(&bak);
        sp_config_free(&disk);
        return;
    }
    sp_config_free(&disk);
    if (sp_write_atomic_verify(BOOT_CFG, bak.data, bak.len) != 0) {
        show_message(VIEW_BACKUPS, "Restore write failed.", "Your config was not changed.", "");
        sp_config_free(&bak);
        reload_configs();
        return;
    }
    sp_logf("restored config from %s", b->full);
    snprintf(line, sizeof(line), "Restored: %s", b->name + 21); /* stamp part */
    show_message(VIEW_LIST, line, "It takes effect on the next reboot.",
                 "Your previous config was backed up first.");
    sp_config_free(&bak);
    reload_configs();
    load_backups();
}

/* ---------------- input ---------------- */

static uint32_t read_pad_mask(void) {
    uint32_t merged = 0;
    int p;
    for (p = 0; p < 4; p++) {
        padData d;
        memset(&d, 0, sizeof(d));
        /* ioPadGetData zero-fills when nothing changed (len == 0):
         * only a read with data counts. */
        if (ioPadGetData((u32)p, &d) != 0 || d.len <= 0) continue;
        if (d.BTN_SELECT)   merged |= BIT(B_SELECT);
        if (d.BTN_L3)       merged |= BIT(B_L3);
        if (d.BTN_START)    merged |= BIT(B_START);
        if (d.BTN_UP)       merged |= BIT(B_UP);
        if (d.BTN_RIGHT)    merged |= BIT(B_RIGHT);
        if (d.BTN_DOWN)     merged |= BIT(B_DOWN);
        if (d.BTN_LEFT)     merged |= BIT(B_LEFT);
        if (d.BTN_L2)       merged |= BIT(B_L2);
        if (d.BTN_R2)       merged |= BIT(B_R2);
        if (d.BTN_L1)       merged |= BIT(B_L1);
        if (d.BTN_R1)       merged |= BIT(B_R1);
        if (d.BTN_TRIANGLE) merged |= BIT(B_TRIANGLE);
        if (d.BTN_CIRCLE)   merged |= BIT(B_CIRCLE);
        if (d.BTN_CROSS)    merged |= BIT(B_CROSS);
        if (d.BTN_SQUARE)   merged |= BIT(B_SQUARE);
        if (d.BTN_R3)       merged |= BIT(B_R3);
    }
    return merged;
}

/* ---------------- drawing ---------------- */

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}

static void fmt_size(char *buf, size_t cap, unsigned long long size) {
    if (size >= 1024 * 1024)
        snprintf(buf, cap, "%.1f MB", (double)size / (1024.0 * 1024.0));
    else if (size >= 1024)
        snprintf(buf, cap, "%llu KB", (size + 512) / 1024);
    else
        snprintf(buf, cap, "%llu B", size);
}

static void trunc_mid(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n < cap) { snprintf(dst, cap, "%s", src); return; }
    if (cap < 8) { snprintf(dst, cap, "%s", ""); return; }
    /* keep the tail: the file name matters more than the root */
    snprintf(dst, cap, "...%s", src + (n - (cap - 4)));
}

static void panel(SDL_Surface *s, int x, int y, int w, int h) {
    ui_rect(s, x, y, w, h, COL_PANEL);
    ui_rect(s, x, y, w, 2, COL_EDGE);
    ui_rect(s, x, y + h - 2, w, 2, COL_EDGE);
    ui_rect(s, x, y, 2, h, COL_EDGE);
    ui_rect(s, x + w - 2, y, 2, h, COL_EDGE);
}

static void draw_list(SDL_Surface *s) {
    char line[256], sz[32];
    int i, enabled = 0;
    for (i = 0; i < g_nplugins; i++) if (g_plugins[i].in_boot) enabled++;

    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    ui_text(s, 36, 22, 42, COL_TEXT, SP_APP_NAME);
    ui_text(s, 38, 70, 18, COL_DIM, "SPRX plugin manager - by " SP_AUTHOR);
    snprintf(line, sizeof(line), "boot_plugins.txt: %d enabled / %d found", enabled, g_nplugins);
    ui_text(s, 830, 34, 18, COL_DIM, line);
    if (!g_boot_existed)
        ui_text(s, 830, 58, 18, COL_AMBER, "boot_plugins.txt does not exist yet");
    snprintf(line, sizeof(line), "no-cobra list: %d entries", sp_config_entry_count(&g_nocobra));
    ui_text(s, 830, 82, 18, COL_FAINT, line);

    /* warning strip */
    ui_rect(s, 36, 106, 1208, 30, COL_AMBER_BG);
    ui_text(s, 48, 112, 18, COL_AMBER,
            "Changes apply on next reboot - some menus (e.g. Matrix) won't load if syscalls are disabled");

    if (g_nplugins == 0) {
        ui_text(s, 36, 200, 26, COL_TEXT, "No .sprx plugins found");
        ui_text(s, 36, 240, 18, COL_DIM,
                "Looked in /dev_hdd0/plugins and /dev_hdd0/tmp (including game folders).");
    }
    /* keep selection visible */
    if (g_sel < g_scroll) g_scroll = g_sel;
    if (g_sel >= g_scroll + VISIBLE_ROWS) g_scroll = g_sel - VISIBLE_ROWS + 1;
    for (i = 0; i < VISIBLE_ROWS; i++) {
        int idx = g_scroll + i, y = 148 + i * 40;
        Plugin *pl;
        if (idx >= g_nplugins) break;
        pl = &g_plugins[idx];
        if (idx == g_sel) ui_rect(s, 30, y - 4, 1220, 36, COL_SEL);
        ui_text(s, 44, y, 26, pl->in_boot ? COL_GREEN : COL_FAINT, pl->in_boot ? "ON" : "OFF");
        {
            char nm[96];
            trunc_mid(nm, sizeof(nm), base_name(pl->path));
            ui_text(s, 128, y, 26, idx == g_sel ? COL_TEXT : COL_DIM, nm);
        }
        if (pl->in_nocobra) ui_text(s, 950, y + 4, 18, COL_AMBER, "NO-COBRA");
        fmt_size(sz, sizeof(sz), pl->size);
        ui_text(s, 1120, y + 4, 18, COL_DIM, sz);
    }

    /* detail bar for the selected plugin */
    ui_rect(s, 0, 596, 1280, 52, COL_PANEL2);
    if (g_nplugins > 0) {
        Plugin *pl = &g_plugins[g_sel];
        char tp[220];
        trunc_mid(tp, sizeof(tp), pl->path);
        ui_text(s, 36, 604, 18, COL_TEXT, tp);
        if (sp_path_is_game_folder_plugin(pl->path))
            ui_text(s, 36, 626, 18, COL_AMBER,
                    "Game menu folder: normally loaded by the game's own loader, not at boot");
        else if (strncmp(pl->path, "/dev_hdd0/tmp/", 14) == 0)
            ui_text(s, 36, 626, 18, COL_DIM,
                    "In /dev_hdd0/tmp: game menus here usually load via a game loader EBOOT");
    }
    ui_text(s, 36, 664, 18, COL_DIM,
            "X: toggle on/off    TRIANGLE: backups    Up/Down: select    Hold START+SELECT: exit");
    if (g_scan_truncated)
        ui_text(s, 36, 688, 18, COL_RED, "Scan limit reached - some plugins are not shown");
}

static void draw_confirm_toggle(SDL_Surface *s) {
    Plugin *pl = (g_pending_plugin >= 0 && g_pending_plugin < g_nplugins)
                     ? &g_plugins[g_pending_plugin] : NULL;
    char tp[220], line[256];
    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    if (!pl) { g_view = VIEW_LIST; return; }
    panel(s, 190, 150, 900, 400);
    ui_text(s, 230, 180, 42, pl->in_boot ? COL_RED : COL_GREEN,
            pl->in_boot ? "DISABLE plugin?" : "ENABLE plugin?");
    {
        char nm[96];
        trunc_mid(nm, sizeof(nm), base_name(pl->path));
        ui_text(s, 230, 240, 26, COL_TEXT, nm);
    }
    trunc_mid(tp, sizeof(tp), pl->path);
    ui_text(s, 230, 282, 18, COL_DIM, tp);
    if (pl->in_boot)
        snprintf(line, sizeof(line), "Its line is removed from boot_plugins.txt.");
    else
        snprintf(line, sizeof(line), "Its line is added to boot_plugins.txt.");
    ui_text(s, 230, 322, 18, COL_TEXT, line);
    ui_text(s, 230, 348, 18, COL_TEXT, "A verified backup of the config is saved first.");
    ui_text(s, 230, 374, 18, COL_DIM, "The change takes effect on the next reboot.");
    if (sp_path_is_game_folder_plugin(pl->path) && !pl->in_boot)
        ui_text(s, 230, 412, 18, COL_AMBER,
                "Note: game-folder menus usually load via the game's loader, not at boot.");
    if (strcmp(base_name(pl->path), "ds45pad_vsh.sprx") == 0 && pl->in_boot)
        ui_text(s, 230, 412, 18, COL_AMBER,
                "Note: this is DS45Pad - disabling turns off DS4/DualSense in the XMB.");
    if (strcmp(base_name(pl->path), "webftp_server.sprx") == 0 && pl->in_boot)
        ui_text(s, 230, 412, 18, COL_AMBER,
                "Note: this is webMAN's FTP plugin - disabling turns off FTP at boot.");
    ui_text(s, 230, 492, 26, COL_ACCENT, "X: confirm");
    ui_text(s, 430, 492, 26, COL_DIM, "O: cancel");
}

static void draw_backups(SDL_Surface *s) {
    char line[256], sz[32];
    int i;
    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    ui_text(s, 36, 22, 42, COL_TEXT, "Backups");
    ui_text(s, 38, 70, 18, COL_DIM,
            "A verified backup of boot_plugins.txt is saved before every change.");
    if (g_nbackups == 0) {
        ui_text(s, 36, 200, 26, COL_TEXT, "No backups yet");
        ui_text(s, 36, 240, 18, COL_DIM,
                "Toggle any plugin and the first backup appears here.");
    }
    if (g_bsel < g_bscroll) g_bscroll = g_bsel;
    if (g_bsel >= g_bscroll + VISIBLE_ROWS) g_bscroll = g_bsel - VISIBLE_ROWS + 1;
    for (i = 0; i < VISIBLE_ROWS; i++) {
        int idx = g_bscroll + i, y = 148 + i * 40;
        Backup *b;
        if (idx >= g_nbackups) break;
        b = &g_backups[idx];
        if (idx == g_bsel) ui_rect(s, 30, y - 4, 1220, 36, COL_SEL);
        snprintf(line, sizeof(line), "%s", b->name + 21); /* stamp part */
        ui_text(s, 44, y, 26, idx == g_bsel ? COL_TEXT : COL_DIM, line);
        ui_text(s, 700, y + 4, 18, COL_FAINT, b->from_hdd ? "HDD copy" : "app copy");
        fmt_size(sz, sizeof(sz), b->size);
        ui_text(s, 1120, y + 4, 18, COL_DIM, sz);
    }
    ui_text(s, 36, 664, 18, COL_DIM, "X: restore this backup    O: back    Up/Down: select");
}

static void prepare_restore_preview(int bidx) {
    SpConfig bak;
    int i;
    g_rp_valid = 0;
    g_rp_count = 0;
    for (i = 0; i < 5; i++) g_rp_entries[i][0] = '\0';
    if (bidx < 0 || bidx >= g_nbackups) return;
    bak.data = NULL; bak.len = 0;
    if (sp_backup_load(g_backups[bidx].full, &bak) != 0) return;
    g_rp_valid = 1;
    g_rp_count = sp_config_entry_count(&bak);
    for (i = 0; i < g_rp_count && i < 5; i++) {
        const char *p;
        int len;
        char tmp[512];
        if (sp_config_entry(&bak, i, &p, &len) != 0) break;
        if (len > 500) len = 500;
        memcpy(tmp, p, (size_t)len);
        tmp[len] = '\0';
        trunc_mid(g_rp_entries[i], sizeof(g_rp_entries[i]), tmp);
    }
    sp_config_free(&bak);
}

static void draw_confirm_restore(SDL_Surface *s) {
    Backup *b = (g_pending_backup >= 0 && g_pending_backup < g_nbackups)
                    ? &g_backups[g_pending_backup] : NULL;
    char line[256];
    int i;
    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    if (!b) { g_view = VIEW_BACKUPS; return; }
    panel(s, 190, 130, 900, 440);
    ui_text(s, 230, 160, 42, COL_AMBER, "RESTORE backup?");
    snprintf(line, sizeof(line), "Backup from %s (%s)", b->name + 21, b->from_hdd ? "HDD copy" : "app copy");
    ui_text(s, 230, 220, 26, COL_TEXT, line);
    if (g_rp_valid) {
        snprintf(line, sizeof(line), "It enables %d plugin(s):", g_rp_count);
        ui_text(s, 230, 262, 18, COL_TEXT, line);
        for (i = 0; i < g_rp_count && i < 5; i++)
            ui_text(s, 250, 288 + i * 24, 18, COL_DIM, g_rp_entries[i]);
    } else {
        ui_text(s, 230, 262, 18, COL_RED, "This backup is damaged and cannot be restored.");
    }
    if (g_pending_backup != 0)
        ui_text(s, 230, 428, 18, COL_AMBER, "Note: this is not the newest backup.");
    ui_text(s, 230, 454, 18, COL_TEXT, "Your current config is backed up first, then replaced.");
    ui_text(s, 230, 512, 26, COL_ACCENT, "X: restore");
    ui_text(s, 430, 512, 26, COL_DIM, "O: cancel");
}

static void draw_message(SDL_Surface *s) {
    ui_rect(s, 0, 0, 1280, 720, COL_BG);
    panel(s, 140, 210, 1000, 280);
    {
        char t1[220], t2[220], t3[220];
        trunc_mid(t1, sizeof(t1), g_msg1);
        trunc_mid(t2, sizeof(t2), g_msg2);
        trunc_mid(t3, sizeof(t3), g_msg3);
        ui_text(s, 180, 260, 26, COL_TEXT, t1);
        ui_text(s, 180, 310, 18, COL_DIM, t2);
        ui_text(s, 180, 340, 18, COL_DIM, t3);
    }
    ui_text(s, 180, 420, 26, COL_ACCENT, "X / O: back");
}

static void draw(SDL_Surface *s) {
    switch (g_view) {
        case VIEW_CONFIRM_TOGGLE:  draw_confirm_toggle(s); break;
        case VIEW_BACKUPS:         draw_backups(s); break;
        case VIEW_CONFIRM_RESTORE: draw_confirm_restore(s); break;
        case VIEW_MESSAGE:         draw_message(s); break;
        default:                   draw_list(s); break;
    }
}

/* ---------------- main ---------------- */

int main(int argc, char **argv) {
    SDL_Surface *screen;
    uint32_t prev_mask = 0;
    Uint32 exit_hold_since = 0, nav_hold_since = 0, nav_last_repeat = 0;
    int nav_dir = 0, running = 1;
    (void)argc;
    (void)argv;

    /* Log first, before anything that can fail (SaberFetch lesson):
     * every startup step leaves a checkpoint line. */
    g_log = fopen(ASSETS "sp.log", "a");
    sp_logf("--- %s v%s start ---", SP_APP_NAME, SP_VERSION);

    if (SDL_Init(display_init_flags() | SDL_INIT_TIMER)) { sp_logf("SDL_Init failed"); return 1; }
    if (runtime_init()) { sp_logf("runtime_init failed"); SDL_Quit(); return 4; }
    sp_logf("checkpoint: runtime ok");

    mkdir(USRDIR_BACKUPS, 0777);
    mkdir(HDD_BACKUPS, 0777);

    screen = display_open();
    if (!screen) {
        sp_logf("display_open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 2;
    }
    sp_logf("checkpoint: display ok");
    if (ui_font_open(ASSETS "fonts/NotoSans-Regular.ttf")) {
        sp_logf("font open failed");
        display_close(); runtime_shutdown(); SDL_Quit();
        return 3;
    }
    if (ioPadInit(7) != 0) {
        sp_logf("ioPadInit failed");
        ui_font_close(); display_close(); runtime_shutdown(); SDL_Quit();
        return 5;
    }
    sp_logf("checkpoint: pad ok");

    reload_configs();
    rescan();
    load_backups();
    sp_logf("checkpoint: scan ok (%d plugins, %d backups)", g_nplugins, g_nbackups);
    g_view = VIEW_LIST;

    while (running) {
        Uint32 frame_start = SDL_GetTicks();
        Uint32 elapsed, now = frame_start;
        uint32_t mask, pressed;
        sysUtilCheckCallback();
        if (runtime_exit_requested()) break;

        mask = read_pad_mask();
        pressed = mask & ~prev_mask;

        /* exit gesture: hold START+SELECT (same as Controller Tester) */
        if ((mask & (BIT(B_START) | BIT(B_SELECT))) == (BIT(B_START) | BIT(B_SELECT))) {
            if (!exit_hold_since) exit_hold_since = now;
            else if (now - exit_hold_since >= 1500) running = 0;
        } else exit_hold_since = 0;

        /* up/down with key repeat */
        {
            int dir = 0, move = 0;
            if (mask & BIT(B_DOWN)) dir = 1;
            else if (mask & BIT(B_UP)) dir = -1;
            if (dir != 0 && dir == nav_dir) {
                if (now - nav_hold_since >= 350 && now - nav_last_repeat >= 80) {
                    move = dir;
                    nav_last_repeat = now;
                }
            } else if (dir != 0) {
                move = dir;
                nav_dir = dir;
                nav_hold_since = now;
                nav_last_repeat = now;
            } else nav_dir = 0;
            if (move && (g_view == VIEW_LIST || g_view == VIEW_BACKUPS)) {
                if (g_view == VIEW_LIST) {
                    g_sel += move;
                    if (g_sel < 0) g_sel = 0;
                    if (g_sel >= g_nplugins) g_sel = g_nplugins ? g_nplugins - 1 : 0;
                } else {
                    g_bsel += move;
                    if (g_bsel < 0) g_bsel = 0;
                    if (g_bsel >= g_nbackups) g_bsel = g_nbackups ? g_nbackups - 1 : 0;
                }
            }
        }

        switch (g_view) {
            case VIEW_LIST:
                if ((pressed & BIT(B_CROSS)) && g_nplugins > 0) {
                    g_pending_plugin = g_sel;
                    g_view = VIEW_CONFIRM_TOGGLE;
                } else if (pressed & BIT(B_TRIANGLE)) {
                    load_backups();
                    g_bsel = 0; g_bscroll = 0;
                    g_view = VIEW_BACKUPS;
                }
                break;
            case VIEW_CONFIRM_TOGGLE:
                if (pressed & BIT(B_CROSS)) {
                    int idx = g_pending_plugin;
                    g_view = VIEW_LIST;
                    do_toggle(idx);
                } else if (pressed & BIT(B_CIRCLE)) {
                    g_view = VIEW_LIST;
                }
                break;
            case VIEW_BACKUPS:
                if ((pressed & BIT(B_CROSS)) && g_nbackups > 0) {
                    g_pending_backup = g_bsel;
                    prepare_restore_preview(g_pending_backup);
                    g_view = VIEW_CONFIRM_RESTORE;
                } else if (pressed & BIT(B_CIRCLE)) {
                    g_view = VIEW_LIST;
                }
                break;
            case VIEW_CONFIRM_RESTORE:
                if (pressed & BIT(B_CROSS)) {
                    int idx = g_pending_backup;
                    g_view = VIEW_BACKUPS;
                    do_restore(idx);
                } else if (pressed & BIT(B_CIRCLE)) {
                    g_view = VIEW_BACKUPS;
                }
                break;
            case VIEW_MESSAGE:
                if (pressed & (BIT(B_CROSS) | BIT(B_CIRCLE)))
                    g_view = g_msg_return;
                break;
        }

        prev_mask = mask;
        draw(screen);
        if (display_present()) break;
        elapsed = SDL_GetTicks() - frame_start;
        if (elapsed < 16) SDL_Delay(16 - elapsed);
    }

    sp_logf("exit");
    ioPadEnd();
    ui_font_close();
    display_close();
    runtime_shutdown();
    SDL_Quit();
    if (g_log) fclose(g_log);
    return 0;
}
