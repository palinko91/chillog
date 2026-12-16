/* WF27 F4 host tests for the dormant RTC read-validation path.
 * Production main/pcf8563.c is compiled unchanged; only the ESP-IDF
 * platform layer is stubbed (tests/host/rtc/stubs) and the I2C registers
 * plus settimeofday are scriptable. No RTC hardware is required or
 * assumed; nothing here claims physical RTC acceptance.
 *
 * Covers: VL rejection, invalid BCD nibbles, out-of-range and impossible
 * calendar values (incl. leap rules), deterministic tm/DST init, NULL
 * handling, and that system time is set only from validated contents
 * (settimeofday catcher) under the existing local-time (mktime) convention.
 */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "pcf8563.h"
#include "driver/i2c_master.h"

/* ---- scriptable platform doubles ---- */
static uint8_t stub_regs[7];
static int stub_probe_rc = ESP_OK;
static int stub_xfer_rc = ESP_OK;
static int stub_add_rc = ESP_OK;

esp_err_t app_i2c_init(void) { return ESP_OK; }
i2c_master_bus_handle_t app_i2c_bus(void) { return (void *)0x1; }

int i2c_master_bus_add_device(i2c_master_bus_handle_t bus,
                              const i2c_device_config_t *cfg,
                              i2c_master_dev_handle_t *ret) {
  (void)bus;
  (void)cfg;
  if (ret)
    *ret = (void *)0x2;
  return stub_add_rc;
}
int i2c_master_probe(i2c_master_bus_handle_t bus, uint16_t addr, int tmo) {
  (void)bus;
  (void)addr;
  (void)tmo;
  return stub_probe_rc;
}
int i2c_master_transmit(i2c_master_dev_handle_t dev, const uint8_t *w,
                        size_t wn, int tmo) {
  (void)dev;
  (void)w;
  (void)wn;
  (void)tmo;
  return ESP_OK;
}
int i2c_master_transmit_receive(i2c_master_dev_handle_t dev, const uint8_t *w,
                                size_t wn, uint8_t *r, size_t rn, int tmo) {
  (void)dev;
  (void)tmo;
  assert(wn == 1 && w[0] == 0x02 && rn == 7);
  if (stub_xfer_rc != ESP_OK)
    return stub_xfer_rc;
  memcpy(r, stub_regs, sizeof(stub_regs));
  return ESP_OK;
}

/* settimeofday catcher (compiled with -Dsettimeofday=host_settimeofday and
 * -D_GNU_SOURCE so the platform declaration is visible): proves the system
 * clock is never set from untrusted RTC contents. The second parameter uses
 * the platform timezone-pointer type, not a generic pointer. */
static int settimeofday_calls = 0;
static struct timeval settimeofday_last;
int host_settimeofday(const struct timeval *tv, const struct timezone *tz) {
  (void)tz;
  settimeofday_calls++;
  if (tv)
    settimeofday_last = *tv;
  return 0;
}

/* ---- helpers ---- */
#define B(v) ((uint8_t)(((uint8_t)((v) / 10) << 4) | (uint8_t)((v) % 10)))
static int failures = 0;
#define CHECK(c)                                                               \
  do {                                                                         \
    if (!(c)) {                                                                \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                      \
      failures++;                                                              \
    }                                                                          \
  } while (0)

/* 2026-10-26 14:32:08, Monday (wday 1). */
static void valid_regs(uint8_t *r) {
  r[0] = B(8);
  r[1] = B(32);
  r[2] = B(14);
  r[3] = B(26);
  r[4] = B(1);
  r[5] = B(10);
  r[6] = B(26);
}

int main(void) {
  struct tm tm;
  uint8_t r[7];

  /* Valid contents convert exactly with deterministic tm/DST init. */
  valid_regs(r);
  memset(&tm, 0xAA, sizeof(tm));
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_OK);
  CHECK(tm.tm_sec == 8 && tm.tm_min == 32 && tm.tm_hour == 14);
  CHECK(tm.tm_mday == 26 && tm.tm_mon == 9 && tm.tm_year == 126);
  CHECK(tm.tm_wday == 1);
  CHECK(tm.tm_yday == 0 && tm.tm_isdst == -1);
  CHECK(pcf8563_regs_to_tm(NULL, &tm) == ESP_ERR_INVALID_ARG);
  CHECK(pcf8563_regs_to_tm(r, NULL) == ESP_ERR_INVALID_ARG);

  /* VL (seconds bit 7): clock integrity lost, never trusted. */
  valid_regs(r);
  r[0] |= 0x80;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);

  /* Non-BCD nibbles in every field position. */
  valid_regs(r);
  r[1] = 0x7A;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[2] = 0x2A;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[3] = 0x3A;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[5] = 0x1A;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[6] = 0x2A;
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  /* All-ones garbage (uninitialized device) is rejected, not decoded. */
  memset(r, 0xFF, sizeof(r));
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);

  /* Out-of-range values with valid BCD. */
  valid_regs(r);
  r[0] = B(60);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[1] = B(60);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[2] = B(24);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[3] = B(0);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[4] = B(7);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[5] = B(0);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[5] = B(13);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);

  /* Impossible calendar dates are rejected, never normalized. */
  valid_regs(r);
  r[3] = B(30);
  r[5] = B(2);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[3] = B(29);
  r[5] = B(2);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  valid_regs(r);
  r[3] = B(31);
  r[5] = B(4);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  /* Leap rules: 2024-02-29 and 2000-02-29 valid, 2100-02-29 and
   * 2026-02-29 invalid. */
  valid_regs(r);
  r[3] = B(29);
  r[5] = B(2);
  r[6] = B(24);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_OK);
  CHECK(tm.tm_mday == 29 && tm.tm_mon == 1 && tm.tm_year == 124);
  valid_regs(r);
  r[3] = B(29);
  r[5] = B(2);
  r[6] = B(0);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_OK);
  valid_regs(r);
  r[3] = B(29);
  r[5] = B(2);
  r[6] = B(26);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);
  /* Year 99 decodes to 1999 (non-leap): Feb 29 rejected. */
  valid_regs(r);
  r[3] = B(29);
  r[5] = B(2);
  r[6] = B(99);
  CHECK(pcf8563_regs_to_tm(r, &tm) == ESP_ERR_INVALID_STATE);

  /* The I2C read path applies the same validation. */
  valid_regs(stub_regs);
  memset(&tm, 0xAA, sizeof(tm));
  CHECK(pcf8563_get_time(&tm) == ESP_OK);
  CHECK(tm.tm_hour == 14 && tm.tm_isdst == -1);
  stub_regs[0] |= 0x80;
  memset(&tm, 0xAA, sizeof(tm));
  CHECK(pcf8563_get_time(&tm) == ESP_ERR_INVALID_STATE);
  stub_regs[0] = 0x08;
  stub_regs[5] = 0x13;
  CHECK(pcf8563_get_time(&tm) == ESP_ERR_INVALID_STATE);
  CHECK(pcf8563_get_time(NULL) == ESP_ERR_INVALID_ARG);
  stub_xfer_rc = ESP_FAIL;
  CHECK(pcf8563_get_time(&tm) == ESP_FAIL);
  stub_xfer_rc = ESP_OK;

  /* System time is set only from validated contents, via mktime (the
   * existing local-time convention; TZ=UTC in run.sh for determinism). */
  valid_regs(stub_regs);
  settimeofday_calls = 0;
  CHECK(pcf8563_sync_system_time() == ESP_OK);
  CHECK(settimeofday_calls == 1);
  CHECK(settimeofday_last.tv_usec == 0);
  {
    struct tm ref;
    memset(&ref, 0, sizeof(ref));
    ref.tm_sec = 8;
    ref.tm_min = 32;
    ref.tm_hour = 14;
    ref.tm_mday = 26;
    ref.tm_mon = 9;
    ref.tm_year = 126;
    ref.tm_isdst = -1;
    CHECK(settimeofday_last.tv_sec == mktime(&ref));
  }
  stub_regs[0] |= 0x80;
  settimeofday_calls = 0;
  CHECK(pcf8563_sync_system_time() == ESP_ERR_INVALID_STATE);
  CHECK(settimeofday_calls == 0);
  stub_regs[0] = 0x08;
  stub_regs[3] = 0x30;
  stub_regs[5] = 0x02;
  settimeofday_calls = 0;
  CHECK(pcf8563_sync_system_time() == ESP_ERR_INVALID_STATE);
  CHECK(settimeofday_calls == 0);

  /* Init probes the device; absence is an honest error, never a clock set. */
  stub_probe_rc = ESP_ERR_NOT_FOUND;
  settimeofday_calls = 0;
  CHECK(pcf8563_init() == ESP_ERR_NOT_FOUND);
  CHECK(settimeofday_calls == 0);
  stub_probe_rc = ESP_OK;
  CHECK(pcf8563_init() == ESP_OK);

  /* WF27 TZ correction: the RTC keeps wall-clock time, so the project zone
   * must be installed before mktime() converts it. Starting from the boot
   * default (UTC — installed explicitly so host /etc/localtime can never
   * leak in), the pre-fix order applies UTC-misread epochs: +3600 s in
   * winter (CET), +7200 s in summer (CEST). The startup initializer fixes
   * both; the helper itself writes no clock. */
  {
    const char *saved_tz = getenv("TZ");
    char saved_buf[64];
    bool had_tz = saved_tz && saved_tz[0];
    if (had_tz) {
      snprintf(saved_buf, sizeof(saved_buf), "%s", saved_tz);
    }
    setenv("TZ", "UTC0", 1);
    tzset(); /* boot default: UTC, independent of host /etc/localtime */
    uint8_t winter[7] = {B(8), B(32), B(14), B(26), B(1), B(10), B(26)};
    uint8_t summer[7] = {B(8), B(32), B(14), B(26), B(0), B(7), B(26)};
    memcpy(stub_regs, winter, sizeof(stub_regs));
    settimeofday_calls = 0;
    CHECK(pcf8563_sync_system_time() == ESP_OK);
    CHECK(settimeofday_calls == 1);
    CHECK(settimeofday_last.tv_sec == 1793025128LL);
    memcpy(stub_regs, summer, sizeof(stub_regs));
    settimeofday_calls = 0;
    CHECK(pcf8563_sync_system_time() == ESP_OK);
    CHECK(settimeofday_calls == 1);
    CHECK(settimeofday_last.tv_sec == 1785076328LL);
    /* Startup initialization as boot performs it (before any conversion). */
    settimeofday_calls = 0;
    pcf8563_init_timezone();
    CHECK(settimeofday_calls == 0);
    CHECK(getenv("TZ") && !strcmp(getenv("TZ"),
                                  "CET-1CEST,M3.5.0,M10.5.0/3"));
    memcpy(stub_regs, winter, sizeof(stub_regs));
    CHECK(pcf8563_sync_system_time() == ESP_OK);
    CHECK(settimeofday_last.tv_sec == 1793021528LL);
    {
      struct tm ref;
      memset(&ref, 0, sizeof(ref));
      ref.tm_sec = 8;
      ref.tm_min = 32;
      ref.tm_hour = 14;
      ref.tm_mday = 26;
      ref.tm_mon = 9;
      ref.tm_year = 126;
      ref.tm_isdst = -1;
      CHECK(settimeofday_last.tv_sec == mktime(&ref));
    }
    /* Idempotent: a second install changes nothing. */
    pcf8563_init_timezone();
    memcpy(stub_regs, winter, sizeof(stub_regs));
    settimeofday_calls = 0;
    CHECK(pcf8563_sync_system_time() == ESP_OK);
    CHECK(settimeofday_last.tv_sec == 1793021528LL);
    memcpy(stub_regs, summer, sizeof(stub_regs));
    settimeofday_calls = 0;
    CHECK(pcf8563_sync_system_time() == ESP_OK);
    CHECK(settimeofday_last.tv_sec == 1785069128LL);
    {
      struct tm ref;
      memset(&ref, 0, sizeof(ref));
      ref.tm_sec = 8;
      ref.tm_min = 32;
      ref.tm_hour = 14;
      ref.tm_mday = 26;
      ref.tm_mon = 6;
      ref.tm_year = 126;
      ref.tm_isdst = -1;
      CHECK(settimeofday_last.tv_sec == mktime(&ref));
    }
    if (had_tz)
      setenv("TZ", saved_buf, 1);
    else
      unsetenv("TZ");
    tzset();
  }

  if (!failures)
    puts("ALL WF27 RTC-VALIDATE GATES PASS.");
  return failures ? 1 : 0;
}
