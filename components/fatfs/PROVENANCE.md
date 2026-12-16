# PROVENANCE — project-local FatFs override (`components/fatfs`)

## Why this directory exists
The pinned ESP-IDF v6.1 FatFs library (`components/fatfs/src/ffconf.h`)
hardcodes `#define FF_FS_EXFAT 0` and offers no Kconfig/menuconfig switch,
so stock firmware can mount FAT12/16/32 only. The user's 32 GB card and any
future exFAT medium need `FF_FS_EXFAT 1`. A command-line `-D` cannot work
(the header `#define` unconditionally wins), and editing the shared SDK
install is forbidden. ESP-IDF resolves same-name components with project
priority (project `components/` before IDF components; later registration
overrides — `tools/cmake/component.cmake`), so a project-local `fatfs`
component is the sanctioned minimal route: identical sources, one changed
configuration line.

## Source provenance
- Origin: `$IDF_PATH/components/fatfs` of the pinned install:
  ESP-IDF v6.1, tag `v6.1`, commit `fff9895c`
  (`change(version): Update version to 6.1.0`), FatFs R0.16 (`sbom.yml`).
- Copy method: `cp -r` of the whole component (124 files), verified
  byte-identical by `diff -r` immediately after copying.
- Functional change: exactly ONE line in `src/ffconf.h`
  (`#define FF_FS_EXFAT 0` -> `1`) plus an explanatory comment
  (6 added / 2 removed lines total in that hunk; comment-only otherwise).
- WF25 addition (second documented hunk, original shape): aggregate format
  observation in `diskio/diskio_sdmmc.{c,h}` — write/TRIM counters +
  enable/snapshot API, default off. Additive only: no SDK line
  removed, no erase/discard call added, removed or reordered, TRIM still
  requested exactly as before (never disabled globally). Covered by the
  extended `verify_override.py` (markers + banned-call checks).
- WF25b correction (same hunk, extended 2026-10-30): observations are now
  bound to a job id + drive (`begin(job, pdrv)`; unrelated-drive writes
  execute but are never counted; snapshots tagged to another job read as
  zero), read coherently under a short `s_fmt_mux` portMUX critical section
  (bounded, no retry loop, no blocking task mutex; timestamps and VBR bytes
  are handled outside the lock, only the small resulting state inside, and
  the lock is never held across SD I/O, erase, logging, UI or filesystem
  work), and carry the construction plan parsed read-only from the real
  formatter's own VBR (both FATs of the BPB FAT size + root sectors + the
  fixed 5 layout sectors; exactly equal to measured construction writes for
  both AUs on the real `f_mkfs` — see `tests/host/format`). Erase is
  reported only from explicit discard entry/exit (`FF_SDMMC_ERASE_*`,
  including DONE_FAIL; a declined discard stays NONE). Still additive only:
  no SDK line removed, no erase/discard call added, removed or reordered
  (checked by the per-file marker + banned-call checks in
  `verify_override.py`).
- WF25 dependency hunk in `CMakeLists.txt`: adds `esp_timer` to
  `PRIV_REQUIRES` (one line, `# WF25` marker) because the observation hook
  timestamps TRIM with `esp_timer_get_time()`. No other build graph change.
- Re-verify anytime: `python3 components/fatfs/verify_override.py`
  (stdlib only; needs `$IDF_PATH` pointing at the pinned v6.1 install).
  It asserts every file except `src/ffconf.h`, the documented WF25
  `diskio_sdmmc.{c,h}` observation hunk, and the one-line `CMakeLists.txt`
  dependency hunk is byte-identical to the SDK
  and that `ffconf.h` differs only by the documented hunk with
  `FF_FS_EXFAT 1` effective.

## What is preserved
Everything else is untouched: `ff.c`/`ff.h`/`ffunicode.c`, the VFS layer
(`vfs_fat*.c`, already `FF_FS_EXFAT`-aware, e.g. size logging width),
disk-I/O call sequences (`diskio_sdmmc.c` behavior unchanged apart from the
documented observation counters), `Kconfig`
(component name, sources, include dirs unchanged; requirements gain only
`esp_timer` in `CMakeLists.txt` for the documented reason), the
Espressif CVE-hardening patches recorded in `sbom.yml`, and the FatFs
license below. LFN stays on HEAP per project `sdkconfig` (exFAT requires
`FF_USE_LFN >= 1`). `FF_LBA64` stays 0 (volumes under 2^32 sectors —
covers SDXC-class cards for logging; no >2 TB claim). FAT/FAT32 behavior
is unchanged; `f_mount()` auto-detects the on-medium type, so existing
supported FAT32 volumes keep mounting with no format/convert/repair step
(the firmware never formats: `format_if_mount_failed=false`).

## Licenses
- FatFs itself: ChaN 1-clause BSD-style license, retained verbatim in
  `src/ff.h` (Copyright (C) 2025, ChaN). Redistribution keeps the notice.
- Component packaging/patches: Espressif Systems (see `sbom.yml`).
- This override adds no new license terms; the configuration change is
  project documentation under the repo's own terms.

## Project configuration deltas (sdkconfig.defaults + sdkconfig)
- `CONFIG_FATFS_LFN_HEAP=y` (WF18): session stems require long filenames;
  exFAT additionally requires `FF_USE_LFN >= 1`.
- `CONFIG_FATFS_USE_LABEL=y` (WF18-exFAT): with `FF_FS_EXFAT=1`, FatFs
  references `FF_USE_LABEL` in value context (`dir_read()` in `ff.c`).
  The stock-unset default compiled only because exFAT code was elided.
  No behavior change to Chillog paths (label APIs are never called).
- Everything else FatFs-related is at SDK defaults (`VOLUME_COUNT=2`,
  `MAX_LFN=255`, `PER_FILE_CACHE=y`, `FS_LOCK=0`, ...), mirrored in
  `tests/host/fatfs_exfat/sdkconfig.h` for the host proof.

## Per-file SHA-256 (tree as committed, `find . -type f | sort | xargs sha256sum`)

```
bb7cd308b388a8817f87f326db7779490af2591dff928b197616e94f8b411826  CMakeLists.txt
fc3cd3cc2c23329a7932bb7b2dedf46f9ccc04787d207e2fdf2b27a9c87f7e7d  Kconfig
c33392e5c649582a3ff91f12b1df9e53331d7769e2e4a479a22f482c8e9fd467  PROVENANCE.md
0d057a5b919c93f5e8055691aa442fc272e09fb2ab24d866655394617cab9585  diskio/diskio.c
d8567d117c4fc63e54e5cab9be1cacae2fa644314bcf2157bd662703c1747500  diskio/diskio_bdl.c
52bbf39ab78d3dac6806b5f2502ca3cc1241a31c9c649bf1368b0d5fe548978e  diskio/diskio_bdl.h
bba1565e87fa425794d646cfbb9fda49a03098902105ee4a253e79c97a6a7663  diskio/diskio_impl.h
c9503c6e8b6e83cba5adf491f3b9f5cc5255515a3df05fdf2961d583eb2f4624  diskio/diskio_rawflash.c
5a8a44bf20e83a4e8db8a2d7cfe05d8ad847bad33523d7b9392b443e6b1dcf01  diskio/diskio_rawflash.h
2dc94f4b4f88e6bbed99557250c079466ebe06b66b0a87ff5369ef09f92f4b8d  diskio/diskio_sdmmc.c
8eff8155bc1e32c63c9bd11f860a40eb432e0881dd1b54d33652ee21aa5ae6fc  diskio/diskio_sdmmc.h
84c0ab7552d592ec88528cdc2740b7bfeb1327c9438029686524cffb064f3b7d  diskio/diskio_wl.c
1ccea0718ee9cfd0e045c11b03762b5376fb3b6502e2c97f69e4fda0ef409500  diskio/diskio_wl.h
5cb8d977ef77542fe16f295d2a11a45e03901c154746c01e75ec15c974b479f0  diskio/private_include/diskio_private.h
06f9689ae44701a656e998f21ca0d4b4ec8b8eaa6f1050d7b7e29e88d8a4d006  diskio/private_include/diskio_sdmmc_private.h
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  fatfs_utils/__init__.py
355ca60504f45e278b3e1c185982cae02a74105be093ffeb7cbda1e1bc1a4982  fatfs_utils/boot_sector.py
5fd4e98fa30cfdb1289c835f7230203ace78a0e84ef8094908384a4c28fb73ca  fatfs_utils/cluster.py
696304536730fa2f93a5ec58d908336a50ec27361dd09437dda92bcdd157cda6  fatfs_utils/entry.py
25dff81611423cfec573707e1aa8a1311cbda9094b5004b4c830b109204ac080  fatfs_utils/exceptions.py
0f91388eccd11e9bdb77dde6dc8887285cbcc871f69e23fdfb206e15fde4304b  fatfs_utils/fat.py
870455f4ca441aeee8f62ad54ab0db2f7a31b3dee6a4d13d852947f2567e18de  fatfs_utils/fatfs_parser.py
d02f615b08d3e8b480c0485a3b27429b356c8dee3a42de0de76b62be6efcf621  fatfs_utils/fatfs_state.py
15cda19b6bc5f970b7e726dfffae8ab793b71fbcd17d9bf8abda6adbe1718f3f  fatfs_utils/fs_object.py
bfc17dcbfa49402675eaed8760a910ce2adc4c7d7cf259bb1316c24a6f6a60df  fatfs_utils/long_filename_utils.py
fb9e378f04f9034b8ce1fdd5534fae8dae2dbfb9406ec148ca628d7f91918372  fatfs_utils/utils.py
48010b7a0d627f7b54ef4e5f40d37983f24947fee16fa32f6fccb7e50d883d44  fatfsgen.py
172b01de483ed028fd7ce6c6ab617abc8e13349b1b65b1157c418cdfdef7f6e0  fatfsparse.py
35ddd7991eef5c60d975c08b9d220d521b16a109ce2df8001a567f489d7f745a  host_test/.build-test-rules.yml
e603799b3774ac348c6e6a44db53d522e3c294107530bd8a81348339da3164e3  host_test/CMakeLists.txt
cb11f30196896d5366c3d3ac961cc23c4dd3bf96ac6222db25ebf991b45a1bad  host_test/README.md
a6d57b714a659e9288b1512ce496a7cbd7dcc51ffc438ef6706714a96010c014  host_test/bdl/CMakeLists.txt
cc5520ccbfe164cc24db1603fb439abfb9435e1d319c5a0141acc52a7df05d26  host_test/bdl/main/CMakeLists.txt
67ab10d2061a6fa4a30289c760fb93a7d7d50dc21a28949e867eccbcd934c209  host_test/bdl/main/idf_component.yml
5432af15c51bd5434df423dfad93bba6d737c09b2f813074c1d21ef4727f11ec  host_test/bdl/main/test_fatfs_bdl.cpp
cbf428d5de5dd1b0458bdbc1f9d553bf944bbae5899d13b0b19f07c2d225ca73  host_test/bdl/partition_table.csv
de8880b7f19d280bdc42e1a5aff2207b80a0a94cd920cb5a2f112b5246fd8ea0  host_test/bdl/pytest_fatfs_bdl_linux.py
92dd4da5914f658449075e635be564efa9152a47418eec6a3f350fd5f183fcb7  host_test/bdl/sdkconfig.defaults
bc5095187b06cccacc73cf9124638e40d443a1f51be4345f02815870f771e3e0  host_test/main/CMakeLists.txt
67ab10d2061a6fa4a30289c760fb93a7d7d50dc21a28949e867eccbcd934c209  host_test/main/idf_component.yml
f5803b830458990ed817edbec9f0b834be818c3c8e7f8c704b5744ef9d3818c2  host_test/main/test_fatfs.cpp
5054b96435fdf6256b613910d3d8910cc5f80170d27eb9a404f6df490d534acc  host_test/main/test_fatfs_vfs.cpp
52497e6c8ac6cc3bce39aa311ee93971f57fb210f8514bdf377a9313f6d88f6a  host_test/partition_table.csv
6385eeb67f1558fd86dea1ce50271346204912bab0f14a6f97081279cb21ab9f  host_test/pytest_fatfs_linux.py
92dd4da5914f658449075e635be564efa9152a47418eec6a3f350fd5f183fcb7  host_test/sdkconfig.defaults
31d6b87cf5d55188ecad01a1ed5d6c003832c6799e2e2097a98676314d3ca832  port/freertos/ffsystem.c
4cde69e6e02c4664a1640c11d4cdf8efae2c3a1948653ebbf3aa1c35f0019a0b  port/linux/ffsystem.c
440aa3d9f3bc4ff2681babd2121247f1ccaa611a3aceb026e045ef3ee4f8facf  project_include.cmake
38c53c93be25a6a5af2c48fcfd9b561f51eab9beb6582b3704fa260c0142c377  sbom.yml
bdd612eb26a326e55bc51488801a9d7ff7aad9f63557cdab445327714ac53239  src/00history.txt
55ee13fe1d2abcf6c6a11aaa0a2eba5aeba511e54dddfde5e3ca4e987d1c4483  src/00readme.txt
19434209f233ce9a6a803a34dd2dcc0ea821d1f308f95ae749ddd91e480d121b  src/diskio.c
9ad9ea857ea7752cb7dcf2f065899eee3abfeec5039598d28cc3cf2acebcbb86  src/diskio.h
b9b79c2c523b9d079b30c19157af15d6c60d0be02ab9ecba353a2e2cde9da253  src/ff.c
0e2721a3a82693adf69aeccafeda25f1790be28cc6aa03c2e6966c7c4f6660f2  src/ff.h
e62e29109cbaf7bd2d69ac345ada20ae9f7691ad9c7a93ccd8a8e79a49c25de0  src/ffconf.h
68e6d533645c81e053ffc9fa6c293a0aa3162d6439151404866931c64f423dd3  src/ffsystem.c
f2e03e97fccd9d7b0614b48ee02b7e49fb21c5196d3ff77ba5d8e4558a064d5d  src/ffunicode.c
b96ac53d8cc6b42ed5f40533bfd883e6fe2f4ec452b90ca9c62d69e304ba5900  test_apps/.build-test-rules.yml
da9caf6c7f6402b966ef2312a832795a063a04de1df2b91ae7add237e9d207e6  test_apps/README.md
f59a8f2913c3c88f0d6ac900f3b20c290cfa53329e650ba5d97a67119de520bd  test_apps/bdl/CMakeLists.txt
94cc6070077efcf82e8be106f7eebef89c3984bbfa597c50689a8e804aa18f74  test_apps/bdl/main/CMakeLists.txt
111147c43cd484ee0fb7d3b4269715972eb61151ddf4f39072962a4a0ab8a5ce  test_apps/bdl/main/test_fatfs_bdl.c
331a674a7e7f6edf3786b4e26bd53082b696236100e2d4661d698d732c6c9eab  test_apps/bdl/partitions.csv
7ed869669e08e0c34ce617791adfe78df65708539d09cf0b7453ef4c5c57af81  test_apps/bdl/pytest_fatfs_bdl.py
c17911b5732214486a0308418fadb32d26e03c984a478885f109d1d18ab373f7  test_apps/bdl/sdkconfig.defaults
2598eed3a92d3903d836b1178da914c008250b8ec20cefe518fbe1e7f1c09f29  test_apps/dyn_buffers/CMakeLists.txt
92ecc9de15f653d1a4020dd411110f5685fa46ae24beab4fd7b184c9f26bbcb9  test_apps/dyn_buffers/README.md
68d58935c18fe75bb35e1acc5d0e03ee4765612769cbe36452b75a07607499d1  test_apps/dyn_buffers/main/CMakeLists.txt
8888366db65bf35746dcaace33feb15f0d123ceeb90a1e9694b8fe26444007fc  test_apps/dyn_buffers/main/test_fatfs_dyn_buffers.c
737a6f1e0477f745a2e4563bd1670006c04a5ce26573161e8091ed9cfe0ca0af  test_apps/dyn_buffers/partitions.csv
08766235aff211b426f23789b2e8253cb2f847b320906fdbe6954812a3605c18  test_apps/dyn_buffers/pytest_fatfs_dyn_buffers.py
e12523803b7ed1779563cb3a1eff26117af422b2458aa214eaed705bc4b5b5fa  test_apps/dyn_buffers/sdkconfig.ci.dyn_buffers
3a51ceec42f069dc9f168e650327a3022d7e04441395c0f5fea32b0efb620485  test_apps/dyn_buffers/sdkconfig.ci.no_dyn_buffers
3fa2eda480d3303fa11e5db28f59df9096c1abb6f367507778a940b71c9de92b  test_apps/dyn_buffers/sdkconfig.defaults
1d698018a4d5bcc4e4aad3ad18633f4ae0350d59325443742a370b23a20a5628  test_apps/flash_ro/CMakeLists.txt
3e3085aa2eaf0da02794deac93a614f7778c04e207f8c366f3dedb504a888fbe  test_apps/flash_ro/README.md
620efb40852dd402ac6711715f4c9bf9a6c15ae2e4821bc0bf6865262aee0d10  test_apps/flash_ro/main/CMakeLists.txt
802156dc297c24a5fc3d7798578fb419ad254410beffd519f3e43bf18dbd9c92  test_apps/flash_ro/main/test_fatfs_flash_ro.c
94e727dd09856d0af7a8014c05b228bc3848251e5d5a8d19a9b5b3caf4153064  test_apps/flash_ro/partitions.csv
6e50087d07e4f185b8eba8b2353f3658b7e0210647ae8bd48c3f21861f78f034  test_apps/flash_ro/pytest_fatfs_flash_ro.py
c17911b5732214486a0308418fadb32d26e03c984a478885f109d1d18ab373f7  test_apps/flash_ro/sdkconfig.defaults
1bf48dc8f3e430841d1c512bab802302c1c4f37ce178d07909b1b37f1ca85867  test_apps/flash_wl/CMakeLists.txt
07409ac4ecdc1f6f0984c483887fb0e3d569309f11282cc42efd3b233bd6beb1  test_apps/flash_wl/README.md
2fbe1d448afa5dca1dcad9a79b320b607bc2d0cef41de0600fc2019bc4faaa1c  test_apps/flash_wl/main/CMakeLists.txt
f760b2f98b1477ba08563c693c4c10197f3a87a9bd9411634d670c9b32bbd6c6  test_apps/flash_wl/main/Kconfig.projbuild
861edf70df6ec07584d361dab73801d0764f9d87bd3899bcee822c35304c92a5  test_apps/flash_wl/main/test_fatfs_flash_wl.c
6e5c53b5bed1c66757e973ac96a8eb9a54248494c4aae9eb5c1ee8d2630f2d15  test_apps/flash_wl/main/test_fatfs_small_partition.c
737a6f1e0477f745a2e4563bd1670006c04a5ce26573161e8091ed9cfe0ca0af  test_apps/flash_wl/partitions.csv
fcc4369efd406c90bf2c19618b2ecc3886864b33c411c02d1a1f67ae57ca648b  test_apps/flash_wl/pytest_fatfs_flash_wl.py
194b49acbfecfb3ac5d4d4bbf206a1294392dc76d70eff64db4e13e90d980c58  test_apps/flash_wl/sdkconfig.ci.auto_fsync
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  test_apps/flash_wl/sdkconfig.ci.default
e12523803b7ed1779563cb3a1eff26117af422b2458aa214eaed705bc4b5b5fa  test_apps/flash_wl/sdkconfig.ci.dyn_buffers
e1b99cf8b097204a43eeda44e155a5000ee717d4cd40203b9ffe1b07f9fbb293  test_apps/flash_wl/sdkconfig.ci.fastseek
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  test_apps/flash_wl/sdkconfig.ci.psram
4ae2a5f25dd71c9a31ba8d78aad0a2da60021976545796d7ac409b3e829b14c9  test_apps/flash_wl/sdkconfig.ci.psram.esp32
181c5585d78bad5acb31dab08d58138e94cd081d899cb0b65479cc1b89657755  test_apps/flash_wl/sdkconfig.ci.release
a2160d6c32fb3c5c396e8d6b6201ecf968a6400a90bb54127a5285292ad981ca  test_apps/flash_wl/sdkconfig.defaults
799f2153d12fbcf48ecff28fd2981d73b7e81fcf29670d9d5ea4ea4032253966  test_apps/sdcard/CMakeLists.txt
ed5ba7cc863e15d8bc743e535c13df37928b05fbbfdfa6b380f185514f69a210  test_apps/sdcard/README.md
930ebcd39bde74cc91ee85345c74baf8a9de9174f0e9584ed47d2aa0f37c78e6  test_apps/sdcard/main/CMakeLists.txt
394b1e6eac00ab318496b834470b7910baaf69030ff439cb4184662026bb5392  test_apps/sdcard/main/test_fatfs_sdcard_main.c
b40cacc083903721fe7f4e8a2f2a9f16cf3b8f9e7a28a600afe3f7ed24fddbe2  test_apps/sdcard/main/test_fatfs_sdmmc.c
96043d8ac3f7ff96cf96a64858142bae9e642b8f3b693892f6bf4c4dfff18a54  test_apps/sdcard/main/test_fatfs_sdspi.c
94e727dd09856d0af7a8014c05b228bc3848251e5d5a8d19a9b5b3caf4153064  test_apps/sdcard/partitions.csv
ab845782b80cfa9f36c299f985d2d582fa325aa20c08b3e830d93c1665761cac  test_apps/sdcard/pytest_fatfs_sdcard.py
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  test_apps/sdcard/sdkconfig.ci.default
e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855  test_apps/sdcard/sdkconfig.ci.psram
4ae2a5f25dd71c9a31ba8d78aad0a2da60021976545796d7ac409b3e829b14c9  test_apps/sdcard/sdkconfig.ci.psram.esp32
8bc28eb452f9b0baec868b8e125eb23eb1b0b8819a0bbe33f4f69e993244386f  test_apps/sdcard/sdkconfig.ci.release
31867de33a2ff2b34c3c4bae4514f943acbc34de9f511bf74c7de5707a3e9e04  test_apps/sdcard/sdkconfig.defaults
58187129648b5a633b1b0f34fd036e19db1d3b83455625421f91311360112308  test_apps/test_fatfs_common/CMakeLists.txt
de786c755847db082c71e1cbf05e281136f4a470c8452fd81f378107c3165e1a  test_apps/test_fatfs_common/test_fatfs_common.c
f8bd8fd9784610733e6fd6d35369ad7fd685b846b4df8c6d2f559d4d2f49b66c  test_apps/test_fatfs_common/test_fatfs_common.h
9647488c26b850ec7c83ff968dded6b60d38d73d02c8b237aaaae5fd9265afe8  test_fatfsgen/test_fatfsgen.py
a213fd9dcf4402208557c6a77d6e78dc4b4b74cc78119cbb43458a63e2a32209  test_fatfsgen/test_fatfsparse.py
014c57ad5f0ae3eeaa101ed054fddada2a59659f51e368f9b53b07626b903e44  test_fatfsgen/test_utils.py
4cf63a8e38e565755ab5394e6af2b1d9de7cc8b65eb15dfaf2802bb36fab3fd9  test_fatfsgen/test_wl_fatfsgen.py
b2e65018334382608affd18ca03cebaf52d135c63d11c0738524c9e17c858c01  verify_override.py
b258f68598159918dff88c28a5d2760e152e6d5d5ccffa5e0299a29609f0d4e1  vfs/esp_vfs_fat.h
ccc064785b246dde4e6fc74f4cfc6bf17fa4d4bb74acbb4e9c04bc72342e368f  vfs/vfs_fat.c
acb540fa33fbac4bd0266bc6bafe147508fdc0314a5c11a362d6c4bff2c955f3  vfs/vfs_fat_bdl.c
709dca2090dd45417c24c73136cb98c376e94124bc6e60e88e66cb83cdc2c4f3  vfs/vfs_fat_internal.h
33ba8730df6309d18534063556f3b3f469f6190c9d4e184ab99a13382ae26d8c  vfs/vfs_fat_sdmmc.c
6a2ec08014e2df6b7dbc35ef150009735ccca7a84834c2658d9be417960d11a1  vfs/vfs_fat_spiflash.c
8fecdcbf2e1e8bcddb3216cf1b6823ffe8d77cdce99af7c9f6e1f027d62d5fdb  wl_fatfsgen.py
```
