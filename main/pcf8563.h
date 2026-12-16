#ifndef PCF8563_H
#define PCF8563_H

#include "esp_err.h"
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PCF8563_I2C_ADDR 0x51

/**
 * @brief Initialize PCF8563 RTC
 * @return esp_err_t ESP_OK on success
 */
esp_err_t pcf8563_init(void);

/**
 * @brief Set RTC time from struct tm
 * @param tm Time structure to set
 * @return esp_err_t ESP_OK on success
 */
esp_err_t pcf8563_set_time(const struct tm *timeinfo);

/**
 * @brief Get RTC time into struct tm
 * @param tm Pointer to store time
 * @return esp_err_t ESP_OK on success
 */
esp_err_t pcf8563_get_time(struct tm *timeinfo);

/**
 * @brief Validate raw RTC registers and convert to struct tm
 *
 * Rejects voltage-low (clock integrity lost), non-BCD nibbles and
 * impossible calendar values; initializes tm deterministically
 * (tm_isdst = -1 under the existing local-time convention). Usable
 * from host tests without hardware.
 * @param regs 7 raw bytes from registers 0x02..0x08
 * @param timeinfo Output (untouched unless ESP_OK)
 * @return ESP_OK when usable, else an error (never fabricated time)
 */
esp_err_t pcf8563_regs_to_tm(const uint8_t regs[7], struct tm *timeinfo);

/**
 * @brief Install the project-local timezone (CET/CEST, Budapest).
 *
 * Must run before any RTC<->system conversion at boot: the RTC
 * keeps wall-clock time and mktime/localtime interpret it in the
 * configured zone. Idempotent; also used by the SNTP and explicit
 * browser clock paths so all owners share one definition.
 */
void pcf8563_init_timezone(void);

/**
 * @brief Synchronize system clock from Hardware RTC
 * @return esp_err_t ESP_OK on success
 */
esp_err_t pcf8563_sync_system_time(void);

#ifdef __cplusplus
}
#endif

#endif // PCF8563_H
