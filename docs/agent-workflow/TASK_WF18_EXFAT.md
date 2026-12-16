# Task WF18-exFAT: enable FAT32 + exFAT via project-local FatFs customization

Status: HOST+BUILD PROVEN (2026-10-29, branch `wf18-sd-storage`, worktree
`/tmp/opencode/chillog-sd18`, from `a111231`). NOT flashed. Device phase
pending user coordination (card OUT now).

## OBSERVED baseline
- Pinned SDK: ESP-IDF v6.1, tag v6.1 (`fff9895c`), FatFs R0.16 (sbom.yml).
- `components/fatfs/src/ffconf.h:294`: `#define FF_FS_EXFAT 0`, no Kconfig switch.
- VFS (`vfs/vfs_fat.c:681`) already branches on `FF_FS_EXFAT`; all consumers
  (ff.c, vfs, diskio) live in the same component, so one macro flips them
  consistently. `-D` on the command line cannot work (header `#define` wins).
- IDF build rule (tools/cmake/component.cmake:164): a later-registered
  same-name component overrides the earlier one; project `components/` is
  searched before IDF components. So the sanctioned minimal route is a
  project-local `components/fatfs` copy with exactly one changed line.
- Firmware SD path (`app_storage.c`) is FS-agnostic (`esp_vfs_fat_*`
  auto-detects FAT/exFAT at mount); only 3 comments say "FAT32".
  Downloads stream via `fread`/`size_t` chunks — no 32-bit size assumption.
- Hardware gate: board revision/schematic/SD routing still UNKNOWN
  (source-compatible pins only: MOSI11/MISO13/SCLK12/CS10).

## Design (minimal, reversible)
1. `components/fatfs/`: byte-identical copy of the pinned SDK component
   (CMakeLists, Kconfig, diskio/, src/, vfs/, port/, sbom.yml) EXCEPT
   `src/ffconf.h`: `FF_FS_EXFAT 0` -> `1` (+ provenance comment).
   `PROVENANCE.md` records SDK commit, per-file SHA-256, the exact diff,
   licenses (ChaN 1-clause BSD in ff.h; Espressif component packaging).
   Required companion config: `CONFIG_FATFS_USE_LABEL=y` (sdkconfig.defaults
   + sdkconfig) — exFAT=1 compiles `FF_USE_LABEL` in value context; the
   unset default only compiled with exFAT elided. LFN stays HEAP.
2. `tests/host/fatfs_exfat/`: compiles the PROJECT component's
   `ff.c`+`ffunicode.c` with the PROJECT `ffconf.h`, plus test-local
   `ffsystem.c` (malloc/free, no-op locks) and file-backed `diskio.c`
   (two disposable images in /tmp/opencode). `f_mkfs` formats one FAT32,
   one exFAT; tests prove both through the real implementation.
3. Comment-only firmware edits: "FAT32" -> "FAT32 or exFAT" (3 sites).
   No driver/pin/CSV/Wi-Fi/UI behavior change.

## Acceptance
- Override verify: all files byte-identical to SDK except ffconf.h one-liner;
  `FF_FS_EXFAT=1` from preprocessor evidence (compile `#error` gate + build log).
- Host: new fatfs_exfat suite ALL PASS (both FS: mkfs/mount/create/write/
  flush/close/reopen/metadata+CSV bytes/qualified-style duplicates/scoped
  delete/capacity/failures) + existing storage/ui_interaction/web/log_session/
  sht45/wifi/dhcp/resources/validate/compatibility ALL PASS.
- Guarded 6.1 build exit 0; build log proves project `components/fatfs`
  selected; app size + touched-file warnings + app-only flash args recorded;
  memory vs WF17 baseline (103323/39828/61440/0).
- Docs: no >4GB CSV claims; limits documented (host image sizes; sessions
  KB-scale; capacity 64-bit; download streams size-agnostic).
- Device phase (user-coordinated, card OUT now): unchanged WF18 gates +
  exFAT card when available; no format/repair of user cards, ever.

## Non-goals
No SDK edit/upgrade, no storage stack replacement, no pin changes, no
hot-swap claims, no push/merge/CI/battery work.
