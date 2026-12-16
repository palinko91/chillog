/* Session filename allocation for Chillog CSV logging.
 *
 * Policy (see docs/reports/REGRESSION_MATRIX.md, WF03, and
 * docs/agent-workflow/TASK_WF09_FOLLOWUPS.md):
 * - NEW session files are created under /storage/logs from a start-based
 *   compact stem: "<YYYYMMDD-HHMMSS>" when the clock is valid, "ID_UUUUUU"
 *   (uptime fallback) when it is not. Full Start/End timestamps live in
 *   the CSV metadata and the period displays, not in the filename.
 * - The in-progress temp name is "<stem>-.csv"; the finalized name is
 *   "<stem>.csv". The trailing dash keeps active/incomplete sessions
 *   visibly distinct from finalized ones without extra state.
 * - NEVER overwrite an existing file: if a candidate name is taken
 *   (same-second restart, clock fallback IDs, interrupted session),
 *   append _2, _3, ... until a free name is found (bounded attempts).
 *   Temp collisions use "<stem>_N-.csv" so temp/final namespaces never
 *   meet. A collision can never destroy a recorded session; the worst
 *   case is a suffixed name, never a truncation.
 * - SPIFFS budget: the stored object name is the VFS path minus the
 *   "/storage" mount prefix, i.e. "/logs/<file>", and the pinned
 *   configuration allows CONFIG_SPIFFS_OBJ_NAME_LEN bytes INCLUDING the
 *   NUL terminator (sdkconfig; enforced in spiffs_hydrogen.c as
 *   strlen(path) > OBJ_NAME_LEN-1). Every candidate is validated
 *   against that budget (directory text + suffix + extension +
 *   terminator) before it is probed.
 * - Only a genuine not-found result (errno == ENOENT) establishes that
 *   a candidate is free. Any other stat failure (notably ENAMETOOLONG
 *   on overlong names) refuses safely instead of handing back a name
 *   whose later creation or rename must fail. (Demonstrated 2026-10-27:
 *   "2026.10.27-2026.10.27_2.csv" needs 34 bytes, so the legacy helper
 *   mistook ENAMETOOLONG for "free" and the finalize rename failed,
 *   leaving completed recordings under temp "--" names.)
 * - Legacy dotted names ("2026.10.27-2026.10.27.csv", temp "--" forms)
 *   are still listed, selected, downloaded and displayed; they are never
 *   renamed, migrated or deleted by this unit.
 *
 * This unit is intentionally dependency-free (libc only) so the production
 * logic is directly exercisable by host tests in tests/host/log_session/.
 *
 * Host-filesystem note: existence is checked with stat() immediately before
 * the caller creates the file while holding the log mutex, so no other
 * Chillog task can race the allocation. This proves the naming logic, not
 * SPIFFS power-loss behavior: on SPIFFS the durable unit is a closed and
 * renamed file; a file open for writing across a power loss may lose its
 * tail or, in the worst case, the file being written.
 */
#ifndef CHILLOG_LOG_SESSION_H
#define CHILLOG_LOG_SESSION_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Suffix attempts after the bare name before giving up. */
#define LOG_SESSION_MAX_SUFFIX 99

/* SPIFFS object-name budget in bytes INCLUDING the NUL terminator.
 * Must equal CONFIG_SPIFFS_OBJ_NAME_LEN in sdkconfig; the host suite
 * feeds the sdkconfig value in and asserts equality, so a config drift
 * fails loudly instead of silently reviving overlong names. */
#define LOG_SESSION_SPIFFS_OBJ_NAME_LEN 32

/* SPIFFS-visible directory portion of session paths: the VFS mount
 * "/storage" is stripped by the driver, so "/storage/logs/<file>" is
 * stored as "/logs/<file>". The +1 in the budget accounts for '/'. */
#define LOG_SESSION_SPIFFS_DIR_LEN 6 /* strlen("/logs/") */

/**
 * Compose a non-existing legacy session path "<dir>/<start>-<end>.csv".
 *
 * @param dir    session directory, e.g. "/storage/logs" (must exist for the
 *               subsequent fopen, but this function does not create it).
 * @param start  start-date or fallback ID string (no '/' allowed).
 * @param end    end-date string, or "-" for the in-progress temp name.
 * @param out    destination buffer for the selected path.
 * @param out_len size of out in bytes.
 * @return 0 and a guaranteed-nonexistent path in out on success;
 *         -1 on invalid arguments, truncation risk, SPIFFS-budget
 *         overflow, non-ENOENT stat errors, or no free name within
 *         LOG_SESSION_MAX_SUFFIX attempts (existing files are untouched).
 */
int log_session_unique_path(const char *dir, const char *start,
                            const char *end, char *out, size_t out_len);

/**
 * Compose a non-existing start-based session path for a compact stem.
 *
 * @param dir     session directory, e.g. "/storage/logs".
 * @param stem    compact start stem: "YYYYMMDD-HHMMSS" or "ID_UUUUUU"
 *                (no '/' allowed and must not end with '-'; a trailing
 *                dash is reserved as the temp mark).
 * @param is_temp nonzero for the in-progress name ("<stem>-.csv" with
 *                "<stem>_N-.csv" collisions), zero for the finalized name
 *                ("<stem>.csv" with "<stem>_N.csv" collisions).
 * @param out     destination buffer for the selected path.
 * @param out_len size of out in bytes.
 * @return 0 and a guaranteed-nonexistent path in out on success;
 *         -1 on invalid arguments, truncation risk, SPIFFS-budget
 *         overflow (checked through the whole _2.._100 collision range),
 *         non-ENOENT stat errors, or no free name within
 *         LOG_SESSION_MAX_SUFFIX attempts (existing files are untouched).
 */
int log_session_unique_stem_path(const char *dir, const char *stem,
                                 int is_temp, char *out, size_t out_len);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_LOG_SESSION_H */
