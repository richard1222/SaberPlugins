#define _POSIX_C_SOURCE 200809L
#include "plugcore.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>

/* ---------- small helpers ---------- */

static int ends_with_sprx(const char *p, size_t n) {
    if (n < 6) return 0; /* at least "a.sprx" */
    return p[n - 5] == '.' &&
           tolower((unsigned char)p[n - 4]) == 's' &&
           tolower((unsigned char)p[n - 3]) == 'p' &&
           tolower((unsigned char)p[n - 2]) == 'r' &&
           tolower((unsigned char)p[n - 1]) == 'x';
}

int sp_is_sprx_name(const char *name) {
    size_t n;
    if (!name) return 0;
    n = strlen(name);
    if (n < 6) return 0; /* ".sprx" alone has no basename */
    return ends_with_sprx(name, n);
}

int sp_path_is_game_folder_plugin(const char *path) {
    /* /dev_hdd0/tmp/<folder>/<file>.sprx : exactly one folder level
     * below tmp. Files directly in tmp and anything under
     * /dev_hdd0/plugins/ are not game-folder plugins. */
    static const char prefix[] = "/dev_hdd0/tmp/";
    size_t plen = sizeof(prefix) - 1, rest, i;
    int slashes = 0;
    if (!path || strncmp(path, prefix, plen) != 0) return 0;
    if (!sp_is_sprx_name(path)) return 0;
    rest = strlen(path + plen);
    if (rest == 0) return 0;
    for (i = 0; i < rest; i++)
        if (path[plen + i] == '/') slashes++;
    return slashes == 1;
}

/* ---------- config storage ---------- */

void sp_config_free(SpConfig *cfg) {
    if (!cfg) return;
    free(cfg->data);
    cfg->data = NULL;
    cfg->len = 0;
}

int sp_config_set(SpConfig *cfg, const char *data, size_t len) {
    char *copy;
    if (!cfg || (!data && len)) return -1;
    copy = (char *)malloc(len + 1);
    if (!copy) return -1;
    if (len) memcpy(copy, data, len);
    copy[len] = '\0';
    free(cfg->data);
    cfg->data = copy;
    cfg->len = len;
    return 0;
}

int sp_config_load(const char *path, SpConfig *cfg, int *existed) {
    FILE *f;
    long size;
    char *buf;
    size_t got;
    if (existed) *existed = 0;
    cfg->data = NULL;
    cfg->len = 0;
    f = fopen(path, "rb");
    if (!f) {
        /* Missing file = empty config, not an error. */
        buf = (char *)malloc(1);
        if (!buf) return -1;
        buf[0] = '\0';
        cfg->data = buf;
        cfg->len = 0;
        return 0;
    }
    if (existed) *existed = 1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    size = ftell(f);
    if (size < 0) { fclose(f); return -1; }
    if ((size_t)size > SP_MAX_CONFIG_BYTES) { fclose(f); return -2; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }
    buf = (char *)malloc((size_t)size + 1);
    if (!buf) { fclose(f); return -1; }
    got = size ? fread(buf, 1, (size_t)size, f) : 0;
    fclose(f);
    if (got != (size_t)size) { free(buf); return -1; }
    buf[size] = '\0';
    if (size && memchr(buf, '\0', (size_t)size)) { free(buf); return -4; }
    cfg->data = buf;
    cfg->len = (size_t)size;
    return 0;
}

/* ---------- line iteration ----------
 * A line span runs from pos to just past its '\n' (or to EOF). The
 * content excludes the '\n' and one trailing '\r'. */

static size_t line_span_end(const SpConfig *cfg, size_t pos) {
    size_t i = pos;
    while (i < cfg->len && cfg->data[i] != '\n') i++;
    if (i < cfg->len) i++; /* include the '\n' */
    return i;
}

static size_t line_content_end(const SpConfig *cfg, size_t pos, size_t span_end) {
    size_t e = span_end;
    if (e > pos && cfg->data[e - 1] == '\n') e--;
    if (e > pos && cfg->data[e - 1] == '\r') e--;
    return e;
}

int sp_config_entry_count(const SpConfig *cfg) {
    size_t pos = 0;
    int n = 0;
    if (!cfg || !cfg->data) return 0;
    while (pos < cfg->len) {
        size_t se = line_span_end(cfg, pos);
        size_t ce = line_content_end(cfg, pos, se);
        if (ce > pos) n++;
        pos = se;
    }
    return n;
}

int sp_config_entry(const SpConfig *cfg, int idx, const char **ptr, int *len) {
    size_t pos = 0;
    int n = 0;
    if (!cfg || !cfg->data || idx < 0) return -1;
    while (pos < cfg->len) {
        size_t se = line_span_end(cfg, pos);
        size_t ce = line_content_end(cfg, pos, se);
        if (ce > pos) {
            if (n == idx) {
                *ptr = cfg->data + pos;
                *len = (int)(ce - pos);
                return 0;
            }
            n++;
        }
        pos = se;
    }
    return -1;
}

int sp_config_contains(const SpConfig *cfg, const char *path) {
    size_t want, pos = 0;
    if (!cfg || !cfg->data || !path) return 0;
    want = strlen(path);
    while (pos < cfg->len) {
        size_t se = line_span_end(cfg, pos);
        size_t ce = line_content_end(cfg, pos, se);
        if (ce - pos == want && memcmp(cfg->data + pos, path, want) == 0)
            return 1;
        pos = se;
    }
    return 0;
}

int sp_config_validate(const SpConfig *cfg, char *err, size_t errcap) {
    size_t pos = 0;
    int line = 0;
    if (err && errcap) err[0] = '\0';
    if (!cfg || !cfg->data) {
        if (err && errcap) snprintf(err, errcap, "no config loaded");
        return -1;
    }
    while (pos < cfg->len) {
        size_t se = line_span_end(cfg, pos);
        size_t ce = line_content_end(cfg, pos, se);
        size_t n = ce - pos, i;
        line++;
        if (n) {
            if (n > SP_MAX_LINE) {
                if (err && errcap) snprintf(err, errcap, "line %d is too long", line);
                return -1;
            }
            if (cfg->data[pos] != '/') {
                if (err && errcap) snprintf(err, errcap, "line %d is not an absolute path", line);
                return -1;
            }
            if (!ends_with_sprx(cfg->data + pos, n)) {
                if (err && errcap) snprintf(err, errcap, "line %d does not end in .sprx", line);
                return -1;
            }
            for (i = 0; i < n; i++) {
                unsigned char c = (unsigned char)cfg->data[pos + i];
                if (c < 0x20 || c == 0x7f) {
                    if (err && errcap) snprintf(err, errcap, "line %d has control characters", line);
                    return -1;
                }
            }
        }
        pos = se;
    }
    return 0;
}

/* ---------- edits ---------- */

int sp_config_add(const SpConfig *cfg, const char *path, SpConfig *out, int *changed) {
    size_t plen, need, o = 0;
    char *buf;
    out->data = NULL;
    out->len = 0;
    if (changed) *changed = 0;
    if (!cfg || !cfg->data || !path) return -1;
    plen = strlen(path);
    if (sp_config_contains(cfg, path))
        return sp_config_set(out, cfg->data, cfg->len);
    need = cfg->len + plen + 4; /* worst case: CRLF + LF + LF */
    buf = (char *)malloc(need + 1);
    if (!buf) return -1;
    if (cfg->len == 0) {
        memcpy(buf + o, "\r\n", 2); o += 2;
    } else {
        memcpy(buf + o, cfg->data, cfg->len); o += cfg->len;
        if (buf[o - 1] != '\n') buf[o++] = '\n';
    }
    memcpy(buf + o, path, plen); o += plen;
    buf[o++] = '\n';
    buf[o] = '\0';
    out->data = buf;
    out->len = o;
    if (changed) *changed = 1;
    return 0;
}

int sp_config_remove(const SpConfig *cfg, const char *path, SpConfig *out, int *removed) {
    size_t want, pos = 0, o = 0;
    char *buf;
    int n = 0;
    out->data = NULL;
    out->len = 0;
    if (removed) *removed = 0;
    if (!cfg || !cfg->data || !path) return -1;
    want = strlen(path);
    buf = (char *)malloc(cfg->len + 1);
    if (!buf) return -1;
    while (pos < cfg->len) {
        size_t se = line_span_end(cfg, pos);
        size_t ce = line_content_end(cfg, pos, se);
        if (ce - pos == want && memcmp(cfg->data + pos, path, want) == 0) {
            n++; /* drop the whole span, terminator included */
        } else {
            memcpy(buf + o, cfg->data + pos, se - pos);
            o += se - pos;
        }
        pos = se;
    }
    buf[o] = '\0';
    out->data = buf;
    out->len = o;
    if (removed) *removed = n;
    return 0;
}

/* ---------- atomic verified write ---------- */

int sp_write_atomic_verify(const char *path, const char *data, size_t len) {
    char tmp[1024];
    FILE *f;
    SpConfig back;
    int ok;
    if (!path || (!data && len)) return -1;
    if (snprintf(tmp, sizeof(tmp), "%s.sp-tmp", path) >= (int)sizeof(tmp))
        return -1;
    f = fopen(tmp, "wb");
    if (!f) return -1;
    if (len && fwrite(data, 1, len, f) != len) { fclose(f); remove(tmp); return -1; }
    if (fflush(f) != 0) { fclose(f); remove(tmp); return -1; }
    (void)fsync(fileno(f));
    if (fclose(f) != 0) { remove(tmp); return -1; }
    if (rename(tmp, path) != 0) { remove(tmp); return -1; }
    /* Read back and byte-compare: only trust what is on disk. */
    back.data = NULL;
    back.len = 0;
    if (sp_config_load(path, &back, NULL) != 0) return -5;
    ok = (back.len == len) && (len == 0 || memcmp(back.data, data, len) == 0);
    sp_config_free(&back);
    return ok ? 0 : -5;
}

/* ---------- backups ---------- */

int sp_backup_write(const char *dir, const char *base, const char *stamp,
                    const SpConfig *cfg, char *out_path, size_t out_cap) {
    int attempt;
    if (!dir || !base || !stamp || !cfg) return -1;
    for (attempt = 1; attempt <= 99; attempt++) {
        char candidate[1024];
        FILE *probe;
        if (attempt == 1)
            snprintf(candidate, sizeof(candidate), "%s/%s.bak-%s", dir, base, stamp);
        else
            snprintf(candidate, sizeof(candidate), "%s/%s.bak-%s-%d", dir, base, stamp, attempt);
        probe = fopen(candidate, "rb");
        if (probe) { fclose(probe); continue; } /* name taken */
        if (sp_write_atomic_verify(candidate, cfg->data, cfg->len) != 0)
            return -1;
        if (out_path && out_cap) {
            if (strlen(candidate) + 1 > out_cap) return -1;
            strcpy(out_path, candidate);
        }
        return 0;
    }
    return -1;
}

int sp_backup_load(const char *path, SpConfig *cfg) {
    char err[128];
    int rc = sp_config_load(path, cfg, NULL);
    if (rc != 0) return rc;
    if (sp_config_validate(cfg, err, sizeof(err)) != 0) {
        sp_config_free(cfg);
        return -3;
    }
    return 0;
}
