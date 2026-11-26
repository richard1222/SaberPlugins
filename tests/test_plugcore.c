/* Host tests for plugcore: run against fixtures copied byte-exact
 * from Rich's console (Evilnat 4.93 Cobra) plus synthetic edge cases.
 * Build: gcc -std=c99 -Wall -Wextra -Werror -Isrc tests/test_plugcore.c src/plugcore.c -o build/test_plugcore
 * Run from the app root so tests/fixtures/... resolves. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "plugcore.h"

static int failures = 0, checks = 0;
#define CHECK(cond, msg) do { checks++; if (!(cond)) { \
    printf("FAIL: %s (line %d)\n", msg, __LINE__); failures++; } } while (0)

static void check_bytes(const SpConfig *cfg, const char *expect, const char *msg) {
    size_t n = strlen(expect);
    checks++;
    if (cfg->len != n || memcmp(cfg->data, expect, n) != 0) {
        printf("FAIL: %s -- got %zu bytes, want %zu\n", msg, cfg->len, n);
        failures++;
    }
}

static void set(SpConfig *c, const char *s) {
    c->data = NULL; c->len = 0;
    if (sp_config_set(c, s, strlen(s)) != 0) { printf("oom\n"); exit(2); }
}

static void write_file(const char *path, const char *data) {
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(2); }
    fwrite(data, 1, strlen(data), f);
    fclose(f);
}

static int file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

int main(void) {
    SpConfig cfg, out, bak;
    const char *p;
    int n, existed, changed, removed;
    char err[128], outpath[1024], tmpdir[256], path[1200];

    /* ---- his real boot_plugins.txt (82 bytes) ---- */
    existed = -1;
    CHECK(sp_config_load("tests/fixtures/boot_plugins.txt", &cfg, &existed) == 0, "load boot fixture");
    CHECK(existed == 1, "boot fixture existed flag");
    CHECK(cfg.len == 82, "boot fixture is 82 bytes");
    CHECK(sp_config_entry_count(&cfg) == 2, "boot fixture has 2 entries");
    CHECK(sp_config_entry(&cfg, 0, &p, &n) == 0 && n == 36 &&
          memcmp(p, "/dev_hdd0/plugins/webftp_server.sprx", 36) == 0, "entry 0 is webftp_server");
    CHECK(sp_config_entry(&cfg, 1, &p, &n) == 0 && n == 42 &&
          memcmp(p, "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx", 42) == 0, "entry 1 is ds45pad_vsh");
    CHECK(sp_config_entry(&cfg, 2, &p, &n) != 0, "entry 2 out of range");
    CHECK(sp_config_contains(&cfg, "/dev_hdd0/plugins/webftp_server.sprx"), "contains webftp");
    CHECK(sp_config_contains(&cfg, "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx"), "contains ds45pad");
    CHECK(!sp_config_contains(&cfg, "/dev_hdd0/tmp/Matrix/Supremacy.sprx"), "Matrix not in boot config");
    CHECK(!sp_config_contains(&cfg, "/dev_hdd0/plugins/webftp_server.spr"), "prefix is not a match");
    CHECK(sp_config_validate(&cfg, err, sizeof(err)) == 0, "boot fixture validates");

    /* no-op edits are byte-exact */
    CHECK(sp_config_add(&cfg, "/dev_hdd0/plugins/webftp_server.sprx", &out, &changed) == 0 &&
          changed == 0, "add existing is a no-op");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/webftp_server.sprx\n/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n", "add existing preserves bytes");
    sp_config_free(&out);
    CHECK(sp_config_remove(&cfg, "/dev_hdd0/tmp/nope.sprx", &out, &removed) == 0 &&
          removed == 0, "remove absent is a no-op");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/webftp_server.sprx\n/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n", "remove absent preserves bytes");
    sp_config_free(&out);

    /* disable each entry: the other survives byte-exact */
    CHECK(sp_config_remove(&cfg, "/dev_hdd0/plugins/webftp_server.sprx", &out, &removed) == 0 &&
          removed == 1, "remove webftp");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx\n", "remove first line bytes");
    sp_config_free(&out);
    CHECK(sp_config_remove(&cfg, "/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx", &out, &removed) == 0 &&
          removed == 1, "remove ds45pad");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/webftp_server.sprx\n", "remove second line bytes");
    /* disable both: only the leading CRLF blank line remains */
    {
        SpConfig step;
        CHECK(sp_config_remove(&out, "/dev_hdd0/plugins/webftp_server.sprx", &step, &removed) == 0, "remove last entry");
        check_bytes(&step, "\r\n", "empty config keeps leading CRLF");
        sp_config_free(&step);
    }
    sp_config_free(&out);
    sp_config_free(&cfg);

    /* ---- his real boot_plugins_nocobra.txt (47 bytes, NO trailing newline) ---- */
    CHECK(sp_config_load("tests/fixtures/boot_plugins_nocobra.txt", &cfg, &existed) == 0, "load nocobra fixture");
    CHECK(cfg.len == 47, "nocobra fixture is 47 bytes");
    CHECK(sp_config_entry_count(&cfg) == 1, "nocobra has 1 entry");
    CHECK(sp_config_add(&cfg, "/dev_hdd0/plugins/new.sprx", &out, &changed) == 0 && changed == 1, "nocobra add");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/webftp_server_noncobra.sprx\n/dev_hdd0/plugins/new.sprx\n",
                "add to file without trailing newline inserts separator");
    sp_config_free(&out);
    CHECK(sp_config_remove(&cfg, "/dev_hdd0/plugins/webftp_server_noncobra.sprx", &out, &removed) == 0 &&
          removed == 1, "nocobra remove only entry");
    check_bytes(&out, "\r\n", "remove only entry leaves CRLF");
    sp_config_free(&out);
    sp_config_free(&cfg);

    /* ---- synthetic edge cases ---- */
    /* empty config gains the format's leading CRLF */
    set(&cfg, "");
    CHECK(sp_config_add(&cfg, "/dev_hdd0/plugins/a.sprx", &out, &changed) == 0 && changed == 1, "empty add");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/a.sprx\n", "empty add bytes");
    sp_config_free(&out); sp_config_free(&cfg);

    /* CRLF line endings throughout: parsed and preserved */
    set(&cfg, "\r\n/dev_hdd0/plugins/a.sprx\r\n/dev_hdd0/plugins/b.sprx\r\n");
    CHECK(sp_config_entry_count(&cfg) == 2, "crlf entries");
    CHECK(sp_config_entry(&cfg, 1, &p, &n) == 0 && n == 24 &&
          memcmp(p, "/dev_hdd0/plugins/b.sprx", 24) == 0, "crlf entry has no CR");
    CHECK(sp_config_remove(&cfg, "/dev_hdd0/plugins/a.sprx", &out, &removed) == 0 && removed == 1, "crlf remove");
    check_bytes(&out, "\r\n/dev_hdd0/plugins/b.sprx\r\n", "crlf remove preserves CRLF");
    sp_config_free(&out); sp_config_free(&cfg);

    /* duplicates: disable removes every copy */
    set(&cfg, "\r\n/x/a.sprx\n/x/a.sprx\n/y/b.sprx\n");
    CHECK(sp_config_remove(&cfg, "/x/a.sprx", &out, &removed) == 0 && removed == 2, "dup remove count");
    check_bytes(&out, "\r\n/y/b.sprx\n", "dup remove bytes");
    sp_config_free(&out); sp_config_free(&cfg);

    /* last line without terminator, removing the FIRST line */
    set(&cfg, "\r\n/x/a.sprx\n/y/b.sprx");
    CHECK(sp_config_remove(&cfg, "/x/a.sprx", &out, &removed) == 0 && removed == 1, "no-trailing remove first");
    check_bytes(&out, "\r\n/y/b.sprx", "no-trailing remove first bytes");
    sp_config_free(&out); sp_config_free(&cfg);

    /* path with spaces is one whole line */
    set(&cfg, "\r\n");
    CHECK(sp_config_add(&cfg, "/dev_hdd0/tmp/My Menu/menu v2.sprx", &out, &changed) == 0, "spaces add");
    CHECK(sp_config_contains(&out, "/dev_hdd0/tmp/My Menu/menu v2.sprx"), "spaces contains");
    CHECK(sp_config_validate(&out, err, sizeof(err)) == 0, "spaces validate");
    sp_config_free(&out); sp_config_free(&cfg);

    /* validation rejects junk */
    set(&cfg, "\r\nrelative/path.sprx\n");
    CHECK(sp_config_validate(&cfg, err, sizeof(err)) != 0, "relative path rejected");
    sp_config_free(&cfg);
    set(&cfg, "\r\n/dev_hdd0/plugins/notsprx.txt\n");
    CHECK(sp_config_validate(&cfg, err, sizeof(err)) != 0, "non-sprx line rejected");
    sp_config_free(&cfg);
    set(&cfg, "\r\n/dev_hdd0/plugins/ok.sprx\n\x01\x02\n");
    CHECK(sp_config_validate(&cfg, err, sizeof(err)) != 0, "control chars rejected");
    sp_config_free(&cfg);
    {
        char big[1200];
        strcpy(big, "\r\n/");
        memset(big + 3, 'a', 1100);
        strcpy(big + 3 + 1100, ".sprx\n");
        set(&cfg, big);
        CHECK(sp_config_validate(&cfg, err, sizeof(err)) != 0, "overlong line rejected");
        sp_config_free(&cfg);
    }

    /* missing file loads as empty */
    existed = -1;
    CHECK(sp_config_load("tests/fixtures/does-not-exist.txt", &cfg, &existed) == 0 &&
          existed == 0 && cfg.len == 0, "missing file is empty config");
    sp_config_free(&cfg);

    /* ---- atomic write + backup/restore in a temp dir ---- */
    strcpy(tmpdir, "/tmp/sp-test-XXXXXX");
    CHECK(mkdtemp(tmpdir) != NULL, "mkdtemp");
    snprintf(path, sizeof(path), "%s/boot_plugins.txt", tmpdir);
    CHECK(sp_write_atomic_verify(path, "\r\n/a/b.sprx\n", strlen("\r\n/a/b.sprx\n")) == 0, "atomic write new");
    CHECK(sp_config_load(path, &cfg, NULL) == 0, "reload written");
    check_bytes(&cfg, "\r\n/a/b.sprx\n", "written bytes exact");
    sp_config_free(&cfg);
    snprintf(path, sizeof(path), "%s/boot_plugins.txt.sp-tmp", tmpdir);
    CHECK(!file_exists(path), "temp file cleaned up");
    snprintf(path, sizeof(path), "%s/boot_plugins.txt", tmpdir);
    CHECK(sp_write_atomic_verify(path, "\r\n/c/d.sprx\n", strlen("\r\n/c/d.sprx\n")) == 0, "atomic overwrite");
    CHECK(sp_config_load(path, &cfg, NULL) == 0 && sp_config_contains(&cfg, "/c/d.sprx"), "overwrite landed");
    sp_config_free(&cfg);

    /* backup: verified write, collision suffix, restore validation */
    set(&cfg, "\r\n/dev_hdd0/plugins/webftp_server.sprx\n");
    CHECK(sp_backup_write(tmpdir, "boot_plugins.txt", "20261126-150000", &cfg,
                          outpath, sizeof(outpath)) == 0, "backup write");
    CHECK(strstr(outpath, "boot_plugins.txt.bak-20261126-150000") != NULL, "backup name has stamp");
    CHECK(sp_backup_write(tmpdir, "boot_plugins.txt", "20261126-150000", &cfg,
                          path, sizeof(path)) == 0, "backup write same stamp");
    CHECK(strstr(path, "-150000-2") != NULL, "backup collision gets -2 suffix");
    CHECK(sp_backup_load(outpath, &bak) == 0, "backup loads and validates");
    check_bytes(&bak, "\r\n/dev_hdd0/plugins/webftp_server.sprx\n", "backup bytes exact");
    sp_config_free(&bak);
    sp_config_free(&cfg);

    /* corrupted backups are refused */
    snprintf(path, sizeof(path), "%s/corrupt.bak", tmpdir);
    write_file(path, "this is not a plugin config\n");
    CHECK(sp_backup_load(path, &bak) == -3, "garbage backup refused");
    write_file(path, "\r\n/dev_hdd0/plugins/ok.sprx\n/dev_hdd0/plugins/evil.txt\n");
    CHECK(sp_backup_load(path, &bak) == -3, "backup with non-sprx line refused");
    write_file(path, "");
    CHECK(sp_backup_load(path, &bak) == 0, "empty backup is valid (empty plugin list)");
    sp_config_free(&bak);

    /* scanner helpers */
    CHECK(sp_is_sprx_name("Supremacy.sprx"), "sprx name");
    CHECK(sp_is_sprx_name("X.SPRX"), "sprx name upper");
    CHECK(sp_is_sprx_name("a.SpRx"), "sprx name mixed");
    CHECK(!sp_is_sprx_name("x.txt"), "txt not sprx");
    CHECK(!sp_is_sprx_name("sprx"), "bare sprx not sprx");
    CHECK(!sp_is_sprx_name(".sprx"), "dot-sprx has no basename");
    CHECK(!sp_is_sprx_name("x.sprx.bak"), "sprx.bak not sprx");
    CHECK(!sp_is_sprx_name(""), "empty not sprx");
    CHECK(sp_path_is_game_folder_plugin("/dev_hdd0/tmp/Matrix/Supremacy.sprx"), "Matrix is game-folder");
    CHECK(!sp_path_is_game_folder_plugin("/dev_hdd0/tmp/Supremacy.sprx"), "tmp root file is not game-folder");
    CHECK(!sp_path_is_game_folder_plugin("/dev_hdd0/plugins/ds45pad/ds45pad_vsh.sprx"), "plugins folder is not game-folder");
    CHECK(!sp_path_is_game_folder_plugin("/dev_hdd0/tmp/Matrix/deep/x.sprx"), "two folders deep is not game-folder");

    printf("plugcore: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
