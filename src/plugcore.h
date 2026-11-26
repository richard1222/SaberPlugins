#ifndef SP_PLUGCORE_H
#define SP_PLUGCORE_H
#include <stddef.h>

/* Pure, host-testable core of SaberPlugins: Cobra/Evilnat boot
 * plugin config parsing/editing, verified backups, atomic writes.
 *
 * The config format (verified on Rich's console, Evilnat 4.93 PEX
 * Cobra 8.5): a text file that starts with an empty line (CRLF),
 * then one absolute .sprx path per line, LF-terminated; the last
 * line may have no trailing newline (boot_plugins_nocobra.txt).
 * All edits preserve every other byte exactly. */

#define SP_MAX_CONFIG_BYTES (256 * 1024)
#define SP_MAX_LINE 1023

typedef struct {
    char *data;   /* owned, NUL-terminated (content itself has no NULs) */
    size_t len;
} SpConfig;

/* Load a config file. A missing file is NOT an error: cfg becomes
 * empty and *existed (if given) is set to 0. Returns 0 on success,
 * -1 on I/O error, -2 when the file exceeds SP_MAX_CONFIG_BYTES,
 * -4 when the file contains a NUL byte. */
int sp_config_load(const char *path, SpConfig *cfg, int *existed);
void sp_config_free(SpConfig *cfg);

/* Adopt a copy of raw bytes as a config. */
int sp_config_set(SpConfig *cfg, const char *data, size_t len);

/* Entries = non-empty lines. Entry text excludes the line terminator
 * and a trailing CR. */
int sp_config_entry_count(const SpConfig *cfg);
int sp_config_entry(const SpConfig *cfg, int idx, const char **ptr, int *len);

/* Exact whole-line match (the config is one path per line, so a path
 * containing spaces is fine). */
int sp_config_contains(const SpConfig *cfg, const char *path);

/* Sanity gate used before any backup is trusted or any config is
 * edited: every non-empty line must be an absolute path to a .sprx,
 * at most SP_MAX_LINE chars. Returns 0 when valid; otherwise -1 and
 * a message in err. */
int sp_config_validate(const SpConfig *cfg, char *err, size_t errcap);

/* Build an edited copy (caller frees out with sp_config_free).
 * add: appends the path as a new final line; *changed is 0 when the
 * path was already present (out is then an exact copy). A completely
 * empty config gains the format's leading CRLF blank line first.
 * remove: drops EVERY line equal to the path; *removed counts them;
 * all other bytes are preserved exactly. */
int sp_config_add(const SpConfig *cfg, const char *path, SpConfig *out, int *changed);
int sp_config_remove(const SpConfig *cfg, const char *path, SpConfig *out, int *removed);

/* Write data to path via a sibling temp file + rename (never a
 * truncate-in-place), then read the file back and byte-compare.
 * Returns 0 only when the bytes on disk are exactly data[0..len). */
int sp_write_atomic_verify(const char *path, const char *data, size_t len);

/* Write cfg as <dir>/<base>.bak-<stamp> (with a -2, -3... suffix if
 * that name is taken), verified by readback. The final path is
 * returned in out_path. Returns 0 on success. */
int sp_backup_write(const char *dir, const char *base, const char *stamp,
                    const SpConfig *cfg, char *out_path, size_t out_cap);

/* Load a backup file and validate its contents. Returns 0 on
 * success, -3 when the content fails validation (corrupt backup),
 * or the sp_config_load codes. */
int sp_backup_load(const char *path, SpConfig *cfg);

/* Scanner helpers. */
int sp_is_sprx_name(const char *name);              /* "x.sprx", any case */
int sp_path_is_game_folder_plugin(const char *path); /* /dev_hdd0/tmp/<folder>/<file>.sprx */

#endif
