/* Shared internal-flash + microSD storage identity and policy (WF18).
 *
 * This unit is intentionally dependency-free (libc only) so the production
 * logic is directly exercisable by host tests in tests/host/storage/.
 *
 * Stores:
 * - internal: SPIFFS at "/storage", sessions in "/storage/logs" (existing
 *   behavior; bare "name.csv" identities stay backward compatible).
 * - sd: FAT32 or exFAT card at "/sdcard" (FatFs auto-detects the volume
 *   type at mount; no format/convert step), Chillog sessions confined to
 *   "/sdcard/chillog" (unrelated card contents are never touched).
 *
 * Qualified identities: SD entries are "sd:name.csv"; bare "name.csv"
 * always means internal. Identical basenames on both stores therefore
 * cannot collide, retarget a selection, or confuse a download/delete.
 * The resolver confines SD paths to the Chillog directory (no '/', no
 * "..", ".csv" suffix required) and enforces per-store name budgets.
 *
 * Destination binding: the full session path chosen at Start time is the
 * binding (kept in the recorder's current-path, as today). There is no
 * mid-session migration; removal/write failure stops that session with an
 * explicit error through the existing write-failure path.
 */

#ifndef CHILLOG_STORAGE_LOGIC_H
#define CHILLOG_STORAGE_LOGIC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  CHILLOG_STORE_INTERNAL = 0,
  CHILLOG_STORE_SD = 1,
  CHILLOG_STORE_NONE = -1,
} chillog_store_t;

/* Session directories (target VFS paths). */
#define CHILLOG_STORE_INTERNAL_DIR "/storage/logs"
#define CHILLOG_STORE_SD_DIR "/sdcard/chillog"

/* SD mount point (the card root; sessions live under CHILLOG_STORE_SD_DIR). */
#define CHILLOG_STORE_SD_MOUNT "/sdcard"

/* SD qualifier prefix in list/selection/download identities. */
#define CHILLOG_STORE_SD_QUAL "sd:"

/* Conservative per-store basename budgets (bytes, excluding NUL):
 * internal keeps the SPIFFS 32-byte object budget ("/logs/" + base);
 * SD uses FAT LFN room with margin for the 256-byte path buffers. */
#define CHILLOG_STORE_INTERNAL_BASE_MAX 25
#define CHILLOG_STORE_SD_BASE_MAX 64

/* Minimum free bytes required to start a session on a store. */
#define CHILLOG_STORE_MIN_FREE_BYTES 8192

/* Parse a list/selection identity. Bare "name.csv" resolves to internal;
 * "sd:name.csv" resolves to SD. Rejects NULL/empty names, embedded '/',
 * "..", missing ".csv" suffix, over-budget basenames and (for SD) an empty
 * base after the qualifier. *base_out points inside identity on success. */
int chillog_store_parse(const char *identity, chillog_store_t *store_out,
                        const char **base_out);

/* Format a qualified identity for a store+basename. Fails (returns -1) when
 * the basename is invalid for the store or the buffer is too small. */
int chillog_store_format(char *out, size_t out_n, chillog_store_t store,
                         const char *base);

/* Resolve a validated identity to its full VFS path. Same validation as
 * parse, plus output truncation safety. */
int chillog_store_resolve(const char *identity, char *out, size_t out_n);

/* Map a full VFS session path back to its list identity: paths under the
 * internal session dir yield the bare basename, paths under the SD Chillog
 * dir yield the qualified form; anything else fails. Used where full paths
 * (recorder completions, active period identity) meet list identities. */
int chillog_store_qualify(const char *full_path, char *out, size_t out_n);

/* Best-effort list identity for a full session path: qualify when the path
 * lives under a known store, else the bare basename (deliberately
 * truncated to fit). Never fails on NULL (yields ""); used where the
 * feed handover needs an identity for foreign paths (host tmpdirs in
 * tests, defensive VFS paths on target). Truncation is documented, not
 * silent: callers prefer qualify for exactness. */
void chillog_store_identity_or_basename(const char *full_path, char *out,
                                        size_t out_n);

/* Store directory for session creation/listing. NULL for NONE. */
const char *chillog_store_dir(chillog_store_t store);

/* Capacity percentage, capacity-safe 64-bit arithmetic. Returns -1 when the
 * total is unknown/zero (caller keeps the previous value, never forces 0). */
int chillog_store_full_pct(uint64_t used_bytes, uint64_t total_bytes);

/* Pick the Start-time destination: prefer a healthy writable SD, else
 * internal flash, else NONE. Readiness/free bytes are measured by the
 * caller (ESP APIs on target, fixtures on host); this is pure policy. */
chillog_store_t chillog_store_pick(int sd_ready, uint64_t sd_free_bytes,
                                   int internal_ready,
                                   uint64_t internal_free_bytes);

#ifdef __cplusplus
}
#endif

#endif /* CHILLOG_STORAGE_LOGIC_H */
