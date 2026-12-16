"""Compile the REAL diskio_sdmmc.c with stubbed ESP/SDMMC and verify the
WF25 aggregate format observation: counting, TRIM scope/timing, gating,
job/drive binding, VBR-planned total, and the WF25c portMUX snapshot
(no unbounded retry: preempted-writer reentrancy + threaded coherence).
No real media, no SDK. Exit 0 only if every gate holds.
"""
from pathlib import Path
import argparse, subprocess, tempfile
p = argparse.ArgumentParser(description=__doc__)
p.add_argument('--repo', type=Path, required=True)
a = p.parse_args()
repo = a.repo.resolve()
fat = repo / 'components' / 'fatfs'

headers = {
'sdkconfig.h': '#pragma once\n#define CONFIG_FATFS_CODEPAGE 437\n#define CONFIG_FATFS_VOLUME_COUNT 2\n#define CONFIG_WL_SECTOR_SIZE 4096\n',
'private_include/diskio_sdmmc_private.h': '#pragma once\n#include "sdmmc_cmd.h"\n',
'sd_protocol_types.h': '#pragma once\n#include "sdmmc_cmd.h"\n',
'freertos/FreeRTOS.h': '#pragma once\n#include <stdint.h>\ntypedef int portMUX_TYPE;\n#define portMUX_INITIALIZER_UNLOCKED 0\nextern _Thread_local int chillog_mux_held;\nvoid chillog_mux_enter(void);\nvoid chillog_mux_exit(void);\n#define portENTER_CRITICAL(x) chillog_mux_enter()\n#define portEXIT_CRITICAL(x) chillog_mux_exit()\n',
'freertos/semphr.h': '#pragma once\ntypedef void *SemaphoreHandle_t;\n',
'esp_err.h': '#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n',
'esp_log.h': '#pragma once\n#define ESP_LOGE(...) ((void)0)\n',
'esp_compiler.h': '#pragma once\n#define unlikely(x) __builtin_expect(!!(x), 0)\n',
'esp_timer.h': '#pragma once\n#include <stdint.h>\nint64_t esp_timer_get_time(void);\n',
'sd_protocol_types.h': '#pragma once\n#include <stdint.h>\n',
'sdmmc_cmd.h': '''#pragma once
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct { struct { uint32_t capacity; int sector_size; } csd; int fake; } sdmmc_card_t;
typedef int sdmmc_erase_arg_t;
#define SDMMC_DISCARD_ARG 1
#define SDMMC_ERASE_ARG 2
esp_err_t sdmmc_get_status(sdmmc_card_t *c);
esp_err_t sdmmc_read_sectors(sdmmc_card_t *c, void *b, unsigned s, unsigned n);
esp_err_t sdmmc_write_sectors(sdmmc_card_t *c, const void *b, unsigned s, unsigned n);
esp_err_t sdmmc_erase_sectors(sdmmc_card_t *c, unsigned s, unsigned n, sdmmc_erase_arg_t a);
esp_err_t sdmmc_can_trim(sdmmc_card_t *c);
esp_err_t sdmmc_can_discard(sdmmc_card_t *c);
''',
}

probe = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "sdmmc_cmd.h"
#include "esp_timer.h"

static int fails = 0;
#define CHECK(c,msg) do { if(!(c)){ puts("FAIL: " msg); fails++; } } while(0)

static int64_t now_us = 1000000;
static sdmmc_card_t card, card2;
static int write_rc = 0, erase_rc = 0, can_trim_rc = 0;
static unsigned last_write_sector, last_write_count, write_calls;
static unsigned last_erase_start, last_erase_count, last_erase_arg, erase_calls;
static const ff_diskio_impl_t *impl;
static int reentrant_erase_seen = -1;
static int reentrant_plan_seen = -2, reenter_on_timestamp = 0;
/* Observer-lock hold counter, driven by the mocked portMUX facade (a real
 * pthread mutex, so concurrent-reader exclusion is faithfully modelled):
 * every SD I/O and timestamp mock below asserts it is zero, proving the
 * lock is never held across I/O, erase or timestamps. The facade never
 * nests (as on target), so reentrant snapshots cannot self-deadlock. */
_Thread_local int chillog_mux_held = 0;
static pthread_mutex_t chillog_mux = PTHREAD_MUTEX_INITIALIZER;
void chillog_mux_enter(void) {
  assert(chillog_mux_held == 0); /* observer lock never nests */
  assert(pthread_mutex_lock(&chillog_mux) == 0);
  chillog_mux_held++;
}
void chillog_mux_exit(void) {
  chillog_mux_held--;
  assert(pthread_mutex_unlock(&chillog_mux) == 0);
}

int64_t esp_timer_get_time(void) {
  assert(chillog_mux_held == 0);
  if (reenter_on_timestamp) {
    /* Forced reader preemption inside the VBR timestamp: the snapshot must
     * return promptly (the old retry loop spun here forever). */
    ff_sdmmc_format_stats_t rs; ff_sdmmc_format_stats(&rs);
    reentrant_plan_seen = (int)rs.planned_sectors;
  }
  return now_us;
}
esp_err_t sdmmc_get_status(sdmmc_card_t *c) { (void)c; return ESP_OK; }
esp_err_t sdmmc_read_sectors(sdmmc_card_t *c, void *b, unsigned s, unsigned n) {
  (void)c; (void)b; (void)s; (void)n; return ESP_OK;
}
esp_err_t sdmmc_write_sectors(sdmmc_card_t *c, const void *b, unsigned s, unsigned n) {
  (void)c; (void)b; last_write_sector = s; last_write_count = n; write_calls++;
  assert(chillog_mux_held == 0);
  return write_rc;
}
esp_err_t sdmmc_erase_sectors(sdmmc_card_t *c, unsigned s, unsigned n, sdmmc_erase_arg_t a) {
  (void)c; last_erase_start = s; last_erase_count = n; last_erase_arg = (unsigned)a; erase_calls++;
  assert(chillog_mux_held == 0);
  { ff_sdmmc_format_stats_t rs; ff_sdmmc_format_stats(&rs);
    reentrant_erase_seen = (int)rs.erase_state; }
  now_us += 120000000; /* emulated 120 s whole-volume discard */
  return erase_rc;
}
esp_err_t sdmmc_can_trim(sdmmc_card_t *c) { (void)c; return can_trim_rc; }
esp_err_t sdmmc_can_discard(sdmmc_card_t *c) { (void)c; return ESP_OK; }
void ff_diskio_register(unsigned char pdrv, const ff_diskio_impl_t *impl_in) {
  (void)pdrv; impl = impl_in;
}

/* A freshly formatted FAT32 VBR: 512 B sectors, 64 spc, 32 reserved,
 * 2 FATs of 1025 sectors, F8 media, signature. Planned construction =
 * 5 + 2*1025 + 64 = 2119 sectors. */
static void make_vbr(uint8_t *b) {
  memset(b, 0, 512);
  b[11] = 0x00; b[12] = 0x02; /* 512 bytes/sector */
  b[13] = 64;                 /* sectors/cluster */
  b[14] = 0x20; b[15] = 0x00; /* 32 reserved */
  b[16] = 2;                  /* two FATs */
  b[21] = 0xF8;               /* media */
  b[36] = 0x01; b[37] = 0x04; /* FAT size 1025 */
  memcpy(b + 82, "FAT32   ", 8);
  b[510] = 0x55; b[511] = 0xAA;
}

/* Concurrent-reader probe (scenario 10): snapshots must stay structurally
 * coherent while the writer advances. Results return via pthread_join, so
 * no shared failure counter can race. */
static int snap_iters = 0;
static void *snap_reader(void *arg) {
  int n = *(int *)arg, bad = 0;
  for (int i = 0; i < n; i++) {
    ff_sdmmc_format_stats_t s; ff_sdmmc_format_stats(&s);
    if (!(s.job == 0 || s.job == 11)) { bad++; continue; }
    if (s.job == 0) {
      if (s.pdrv || s.erase_state || s.write_sectors || s.write_calls ||
          s.planned_sectors || s.trim_start || s.trim_count || s.trim_ms || s.plan_us) bad++;
    } else {
      if (s.pdrv != 0) bad++;
      if (s.erase_state > 2) bad++; /* scripted run never fails trims */
      if (!((s.planned_sectors == 0) || (s.planned_sectors == 2119))) bad++;
      if (!((s.planned_sectors == 0) == (s.plan_us == 0))) bad++;
      if (s.erase_state == 0 && (s.trim_count || s.trim_ms)) bad++;
      if (s.erase_state == 2 && s.trim_count == 0) bad++;
    }
  }
  return (void *)(intptr_t)bad;
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  card.csd.capacity = 60122064; card.csd.sector_size = 512;
  card2.csd.capacity = 100; card2.csd.sector_size = 512;
  ff_diskio_register_sdmmc(0, &card);
  ff_diskio_register_sdmmc(1, &card2);
  assert(impl && impl->write && impl->ioctl);
  uint8_t buf[512]; memset(buf, 0, sizeof(buf));
  uint8_t vbr[512]; make_vbr(vbr);
  ff_sdmmc_format_stats_t st;

  /* 1. disabled by default: IO executes, nothing counted. */
  assert(impl->write(0, buf, 100, 3) == RES_OK);
  { DWORD range[2] = {0, 999}; assert(impl->ioctl(0, CTRL_TRIM, range) == RES_OK); }
  ff_sdmmc_format_stats(&st);
  CHECK(st.job == 0 && st.write_sectors == 0 && st.write_calls == 0, "writes uncounted while disabled");
  CHECK(st.trim_count == 0 && st.trim_ms == 0 && st.erase_state == 0, "trim unrecorded while disabled");
  CHECK(write_calls == 1 && erase_calls == 1, "IO itself unaffected");

  /* 2. begin binds job + drive: completed writes counted, failed excluded,
   * unrelated-drive writes executed but never counted. */
  ff_sdmmc_format_begin(7, 0);
  assert(impl->write(0, buf, 100, 3) == RES_OK);
  assert(impl->write(0, buf, 200, 5) == RES_OK);
  assert(impl->write(1, buf, 10, 50) == RES_OK); /* other drive: ignored */
  write_rc = ESP_FAIL;
  assert(impl->write(0, buf, 300, 7) != RES_OK);
  write_rc = ESP_OK;
  ff_sdmmc_format_stats(&st);
  CHECK(st.job == 7 && st.pdrv == 0, "snapshot tagged to job and drive");
  CHECK(st.write_sectors == 8 && st.write_calls == 2, "completed writes aggregated");
  CHECK(st.planned_sectors == 0, "no plan before any VBR write");
  CHECK(last_write_sector == 300 && last_write_count == 7, "failed write still issued");

  /* 3. TRIM entry/exit: scope, duration, explicit states; a reentrant
   * snapshot inside the blocking erase observes ACTIVE. */
  now_us += 1000000;
  { DWORD range[2] = {0, 60122063}; assert(impl->ioctl(0, CTRL_TRIM, range) == RES_OK); }
  ff_sdmmc_format_stats(&st);
  CHECK(st.trim_start == 0 && st.trim_count == 60122064, "whole-volume discard scope recorded");
  CHECK(last_erase_arg == SDMMC_DISCARD_ARG, "discard arg preserved");
  CHECK(st.trim_ms == 120000, "discard duration measured in ms");
  CHECK(st.erase_state == 2, "erase done-ok after exit");
  CHECK(reentrant_erase_seen == 1, "erase active observable mid-discard");

  /* 4. the formatter's own VBR establishes the planned total (read-only
   * snoop: buffer bytes only, IO untouched). FAT data must not validate. */
  assert(impl->write(0, vbr, 63, 1) == RES_OK);
  ff_sdmmc_format_stats(&st);
  CHECK(st.planned_sectors == 2119, "planned total from the real VBR layout");
  CHECK(st.plan_us > 0, "construction-start timestamp recorded");
  { uint8_t fatsec[512]; memset(fatsec, 0, sizeof(fatsec));
    fatsec[0] = 0xF8; fatsec[1] = 0xFF; /* FAT[0] media + fill */
    assert(impl->write(0, fatsec, 1000, 4) == RES_OK);
    ff_sdmmc_format_stats(&st);
    CHECK(st.planned_sectors == 2119, "FAT data never re-plans"); }

  /* 5. end fences (data retained, tagged); reset clears for the next job. */
  ff_sdmmc_format_end();
  assert(impl->write(0, buf, 400, 9) == RES_OK);
  ff_sdmmc_format_stats(&st);
  CHECK(st.write_sectors == 8 + 1 + 4, "writes fenced after end, data retained");
  CHECK(st.job == 7, "tag retained for the post-job read");
  ff_sdmmc_format_reset();
  ff_sdmmc_format_stats(&st);
  CHECK(st.job == 0 && st.write_sectors == 0 && st.planned_sectors == 0 &&
        st.erase_state == 0 && st.plan_us == 0, "reset clears for the next job");

  /* 6. declined discard: no trim call, erase stays NONE (never inferred). */
  ff_sdmmc_format_begin(8, 0);
  can_trim_rc = ESP_FAIL;
  { DWORD range[2] = {0, 999}; assert(impl->ioctl(0, CTRL_TRIM, range) != RES_OK); }
  can_trim_rc = ESP_OK;
  assert(impl->write(0, vbr, 63, 1) == RES_OK);
  ff_sdmmc_format_stats(&st);
  CHECK(st.erase_state == 0 && st.trim_count == 0, "declined discard stays NONE");
  CHECK(st.planned_sectors == 2119 && st.write_sectors == 1, "construction observable without erase");
  ff_sdmmc_format_end();

  /* 7. failed discard: recorded DONE_FAIL with timing; IO still attempted. */
  ff_sdmmc_format_begin(9, 0);
  erase_rc = ESP_FAIL;
  { DWORD range[2] = {0, 999}; assert(impl->ioctl(0, CTRL_TRIM, range) != RES_OK); }
  erase_rc = ESP_OK;
  ff_sdmmc_format_stats(&st);
  CHECK(st.erase_state == 3, "failed erase recorded");
  CHECK(st.trim_ms == 120000, "failed erase timing measured");
  CHECK(erase_calls == 3, "failed erase still issued to the card");
  ff_sdmmc_format_end();

  /* 8. NULL snapshot is a safe no-op. */
  ff_sdmmc_format_stats(NULL);

  /* 9. WF25c: a reader forced inside the VBR timestamp (the old seqlock's
   * preempted-writer window) returns promptly with a coherent view. The
   * python runner kills a hang via timeout, so a spin is a loud FAIL. */
  ff_sdmmc_format_begin(10, 0);
  reenter_on_timestamp = 1;
  reentrant_plan_seen = -2;
  assert(impl->write(0, vbr, 63, 1) == RES_OK);
  reenter_on_timestamp = 0;
  ff_sdmmc_format_stats(&st);
  CHECK(reentrant_plan_seen == 0, "reentrant snapshot during plan publish returns");
  CHECK(st.planned_sectors == 2119, "plan published despite reentrant reader");
  ff_sdmmc_format_end();

  /* 10. WF25c: concurrent readers observe structurally coherent snapshots
   * while the writer advances: fields never mix across updates. */
  { ff_sdmmc_format_begin(11, 0);
    snap_iters = 3000;
    pthread_t th[2];
    void *ret[2];
    assert(pthread_create(&th[0], NULL, snap_reader, &snap_iters) == 0);
    assert(pthread_create(&th[1], NULL, snap_reader, &snap_iters) == 0);
    assert(impl->write(0, buf, 500, 2) == RES_OK);
    { DWORD range[2] = {0, 999}; assert(impl->ioctl(0, CTRL_TRIM, range) == RES_OK); }
    assert(impl->write(0, vbr, 63, 1) == RES_OK);
    assert(impl->write(0, buf, 600, 3) == RES_OK);
    assert(pthread_join(th[0], &ret[0]) == 0);
    assert(pthread_join(th[1], &ret[1]) == 0);
    CHECK(ret[0] == 0 && ret[1] == 0, "concurrent snapshots stay coherent");
    ff_sdmmc_format_end(); }

  if (!fails) puts("ALL WF25/WF25b/WF25c DISKIO-OBSERVE GATES PASS.");
  return fails ? 1 : 0;
}
'''

with tempfile.TemporaryDirectory(prefix='chillog-diskio-observe-') as d:
    out = Path(d)
    for name, text in headers.items():
        q = out / name
        q.parent.mkdir(parents=True, exist_ok=True)
        q.write_text(text)
    (out / 'probe.c').write_text(probe)
    subprocess.run(['gcc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                    '-Wno-unused-variable', '-pthread',
                    '-include', 'stdbool.h', '-include', 'assert.h',
                    '-include', 'sdmmc_cmd.h',
                    '-I' + str(out),
                    '-I' + str(fat / 'diskio'),
                    '-I' + str(fat / 'diskio' / 'private_include'),
                    '-I' + str(fat / 'src'),
                    str(fat / 'diskio' / 'diskio_sdmmc.c'), str(out / 'probe.c'),
                    '-o', str(out / 'probe')], check=True)
    try:
        # A hung snapshot (unbounded retry) must fail loudly, not hang CI.
        r = subprocess.run([str(out / 'probe')], timeout=20)
    except subprocess.TimeoutExpired:
        print("FAIL: probe hung (snapshot never returned)")
        raise SystemExit(1)
    raise SystemExit(r.returncode)
