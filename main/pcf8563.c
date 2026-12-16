#include "pcf8563.h"
#include "app_i2c.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

static const char *TAG = "PCF8563";

// Per-transaction timeout, same 100 ms budget as the legacy-driver version.
#define PCF8563_XFER_TIMEOUT_MS 100

// PCF8563 Registers
#define REG_CTRL_STAT1 0x00
#define REG_CTRL_STAT2 0x01
#define REG_SEC 0x02
#define REG_MIN 0x03
#define REG_HOUR 0x04
#define REG_DAY 0x05
#define REG_WEEK 0x06
#define REG_MON 0x07
#define REG_YEAR 0x08

// Device handle on the shared I2C0 bus; added lazily.
static i2c_master_dev_handle_t s_dev = NULL;

static uint8_t bcd2dec(uint8_t bcd) { return ((bcd >> 4) * 10) + (bcd & 0x0F); }

static uint8_t dec2bcd(uint8_t dec) { return ((dec / 10) << 4) | (dec % 10); }

/* A nibble pair is valid BCD only when both nibbles are decimal digits.
 * Uninitialized/garbage registers (e.g. 0xFF) decode to wild values under
 * bcd2dec and must be rejected before conversion. */
static bool bcd_is_valid(uint8_t bcd) {
  return (bcd & 0xF0) <= 0x90 && (bcd & 0x0F) <= 0x09;
}

static int rtc_days_in_month(int year_full, int mon_1_12) {
  static const uint8_t days[12] = {31, 28, 31, 30, 31, 30,
                                   31, 31, 30, 31, 30, 31};
  if (mon_1_12 == 2) {
    bool leap = (year_full % 4 == 0) &&
                (year_full % 100 != 0 || year_full % 400 == 0);
    return leap ? 29 : 28;
  }
  return days[mon_1_12 - 1];
}

/* See pcf8563.h. Pure validation/conversion: no I2C, no clock writes. */
esp_err_t pcf8563_regs_to_tm(const uint8_t regs[7], struct tm *timeinfo) {
  if (!regs || !timeinfo)
    return ESP_ERR_INVALID_ARG;
  /* VL (seconds bit 7): the supply dipped and clock integrity is lost.
   * Never trust the remaining fields. */
  if (regs[0] & 0x80)
    return ESP_ERR_INVALID_STATE;
  uint8_t sec = regs[0] & 0x7F;
  uint8_t min = regs[1] & 0x7F;
  uint8_t hour = regs[2] & 0x3F;
  uint8_t day = regs[3] & 0x3F;
  uint8_t wday = regs[4] & 0x07;
  uint8_t mon = regs[5] & 0x1F;
  uint8_t year = regs[6];
  if (!bcd_is_valid(sec) || !bcd_is_valid(min) || !bcd_is_valid(hour) ||
      !bcd_is_valid(day) || !bcd_is_valid(wday) || !bcd_is_valid(mon) ||
      !bcd_is_valid(year))
    return ESP_ERR_INVALID_STATE;
  int i_sec = bcd2dec(sec);
  int i_min = bcd2dec(min);
  int i_hour = bcd2dec(hour);
  int i_day = bcd2dec(day);
  int i_wday = bcd2dec(wday);
  int i_mon = bcd2dec(mon);
  int i_year = bcd2dec(year) + 100; /* Assume 20xx */
  if (i_sec > 59 || i_min > 59 || i_hour > 23 || i_day < 1 || i_day > 31 ||
      i_wday > 6 || i_mon < 1 || i_mon > 12)
    return ESP_ERR_INVALID_STATE;
  if (i_day > rtc_days_in_month(1900 + i_year, i_mon))
    return ESP_ERR_INVALID_STATE; /* e.g. Feb 30: never normalize silently */
  /* Deterministic init: the whole struct is defined (no stack garbage into
   * mktime); tm_isdst = -1 keeps the existing local-time convention. */
  memset(timeinfo, 0, sizeof(*timeinfo));
  timeinfo->tm_sec = i_sec;
  timeinfo->tm_min = i_min;
  timeinfo->tm_hour = i_hour;
  timeinfo->tm_mday = i_day;
  timeinfo->tm_mon = i_mon - 1; /* tm_mon is 0-11 */
  timeinfo->tm_year = i_year;
  timeinfo->tm_wday = i_wday;
  timeinfo->tm_isdst = -1;
  return ESP_OK;
}

static esp_err_t pcf8563_dev(void) {
  if (s_dev != NULL)
    return ESP_OK;
  ESP_RETURN_ON_ERROR(app_i2c_init(), TAG, "shared I2C bus unavailable");
  const i2c_device_config_t dev_cfg = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = PCF8563_I2C_ADDR,
      .scl_speed_hz = APP_I2C_CLK_HZ,
  };
  ESP_RETURN_ON_ERROR(
      i2c_master_bus_add_device(app_i2c_bus(), &dev_cfg, &s_dev), TAG,
      "add PCF8563 device failed");
  return ESP_OK;
}

esp_err_t pcf8563_init(void) {
  ESP_RETURN_ON_ERROR(pcf8563_dev(), TAG, "PCF8563 device unavailable");
  // Check if device is present
  esp_err_t ret =
      i2c_master_probe(app_i2c_bus(), PCF8563_I2C_ADDR, PCF8563_XFER_TIMEOUT_MS);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Device not found at 0x%02X", PCF8563_I2C_ADDR);
    return ret;
  }

  // Initialize: disable test mode, enable clock
  uint8_t data[2] = {REG_CTRL_STAT1, 0x00};
  ret = i2c_master_transmit(s_dev, data, sizeof(data), PCF8563_XFER_TIMEOUT_MS);
  if (ret == ESP_OK) {
    ESP_LOGI(TAG, "Initialized successfully");
  }
  return ret;
}

esp_err_t pcf8563_set_time(const struct tm *timeinfo) {
  ESP_RETURN_ON_ERROR(pcf8563_dev(), TAG, "PCF8563 device unavailable");
  uint8_t data[8];
  data[0] = REG_SEC;
  data[1] = dec2bcd(timeinfo->tm_sec);
  data[2] = dec2bcd(timeinfo->tm_min);
  data[3] = dec2bcd(timeinfo->tm_hour);
  data[4] = dec2bcd(timeinfo->tm_mday);
  data[5] = dec2bcd(timeinfo->tm_wday);
  data[6] = dec2bcd(timeinfo->tm_mon + 1); // RTC month is 1-12
  data[7] = dec2bcd(timeinfo->tm_year % 100);

  esp_err_t ret =
      i2c_master_transmit(s_dev, data, sizeof(data), PCF8563_XFER_TIMEOUT_MS);
  if (ret == ESP_OK) {
    ESP_LOGI(TAG, "Time set: %04d-%02d-%02d %02d:%02d:%02d",
             timeinfo->tm_year + 1900, timeinfo->tm_mon + 1, timeinfo->tm_mday,
             timeinfo->tm_hour, timeinfo->tm_min, timeinfo->tm_sec);
  }
  return ret;
}

esp_err_t pcf8563_get_time(struct tm *timeinfo) {
  ESP_RETURN_ON_ERROR(pcf8563_dev(), TAG, "PCF8563 device unavailable");
  if (!timeinfo)
    return ESP_ERR_INVALID_ARG;
  uint8_t reg = REG_SEC;
  uint8_t data[7];

  esp_err_t ret = i2c_master_transmit_receive(s_dev, &reg, sizeof(reg), data,
                                              sizeof(data),
                                              PCF8563_XFER_TIMEOUT_MS);
  if (ret != ESP_OK)
    return ret;

  /* Dormant-path validation: VL, non-BCD nibbles and impossible calendar
   * values are rejected here, so untrusted RTC contents can never reach
   * the system clock (sync only applies ESP_OK results). */
  if (pcf8563_regs_to_tm(data, timeinfo) != ESP_OK) {
    ESP_LOGW(TAG, "RTC contents invalid (VL/BCD/calendar); time not used");
    return ESP_ERR_INVALID_STATE;
  }
  return ESP_OK;
}

/* Project-local timezone (Hungary/Budapest, CET/CEST). The RTC keeps wall-clock
 * time, so this must be installed before any RTC<->system conversion
 * (boot sync, SNTP, browser clock set). Single definition; all owners share
 * it. Idempotent. */
#define CHILLOG_LOCAL_TZ "CET-1CEST,M3.5.0,M10.5.0/3"

void pcf8563_init_timezone(void) {
  setenv("TZ", CHILLOG_LOCAL_TZ, 1);
  tzset();
}

esp_err_t pcf8563_sync_system_time(void) {
  struct tm rtc_time;
  /* Only validated RTC contents reach the system clock: get_time rejects
   * VL, non-BCD and impossible calendar values, so an untrusted device can
   * never step the clock. The existing local-time convention (mktime) is
   * unchanged for trusted contents. */
  esp_err_t ret = pcf8563_get_time(&rtc_time);
  if (ret == ESP_OK) {
    time_t t = mktime(&rtc_time);
    struct timeval tv = {.tv_sec = t, .tv_usec = 0};
    settimeofday(&tv, NULL);
    ESP_LOGI(TAG,
             "System time synchronized from RTC: %04d-%02d-%02d %02d:%02d:%02d",
             rtc_time.tm_year + 1900, rtc_time.tm_mon + 1, rtc_time.tm_mday,
             rtc_time.tm_hour, rtc_time.tm_min, rtc_time.tm_sec);
  } else {
    ESP_LOGW(TAG,
             "RTC time invalid or device not found, system time not synced");
  }
  return ret;
}
