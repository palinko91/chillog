# WF18-exFAT host proof (`tests/host/fatfs_exfat/`)

Compiles the **project-local** FatFs override (`components/fatfs`, with
`FF_FS_EXFAT=1`) for the host and exercises it against two disposable
file-backed disk images — no SD hardware, no OS mkfs tools, no installs.

- `run.sh`: (1) runs `components/fatfs/verify_override.py` (override is
  exactly one documented hunk vs pinned SDK v6.1), (2) builds with the
  firmware's resolved `CONFIG_FATFS_*` macro set, (3) runs the tests.
  Images land in `/tmp/opencode/chillog-fatfs-{fat32,exfat}.img` (64 MiB
  each — the validated limit of this proof, not a claim about bigger cards).
- `test_fatfs_exfat.c`: `f_mkfs` formats drive 0 as FAT32 and drive 1 as
  exFAT, then each volume proves mount + auto-detected type (`fs.fs_type`),
  mkdir, session-style long-name create/write/`f_sync`/close/reopen,
  metadata+CSV byte-exact readback, duplicate-create `FR_EXIST`, scoped
  deletion with a root canary left untouched, `f_getfree` capacity with
  64-bit percent math, and failure paths (bad/unmounted drive,
  missing file, write-to-read-only).
- `diskio_host.c`: file-backed 512-byte-sector disk I/O for both drives
  (implements `GET_SECTOR_SIZE`; firmware build uses variable sector mode).
- `ffsystem_host.c`: malloc-backed `ff_memalloc`, no-op locks (single
  thread), fixed `get_fattime` (FF_FS_NORTC=0 needs it).

Firmware sessions stay KB-scale; nothing here claims >4 GB CSV support.
Download streaming is chunk-based (`fread`/`size_t`) with no 32-bit file
assumption (see `main/web_server.c`).
