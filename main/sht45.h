#pragma once

#include "esp_err.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// SHT45 I2C address (ADDR pin low = 0x44)
#define SHT45_I2C_ADDR 0x44

// Share I2C0 with the touch controller (GT911 is 0x5D/0x14, no conflict).
// The bus is created once by app_i2c_init() (see main/app_i2c.h); this module
// adds its own device handle to it.
#define SHT45_I2C_PORT I2C_NUM_0

/**
 * Initialize the SHT45 sensor.
 * NOTE: the shared I2C0 bus must exist (app_i2c_init); this function adds
 * the SHT45 device to it and verifies the sensor is reachable.
 */
esp_err_t sht45_init(void);

/**
 * Read temperature and humidity from the SHT45.
 * @param temperature  Output: temperature in degrees Celsius
 * @param humidity     Output: relative humidity in percent (datasheet
 *                     formula -6 + 125 * raw / 65535, clamped to 0-100)
 * @return ESP_OK on success.
 *         ESP_ERR_INVALID_ARG if an output pointer is NULL.
 *         ESP_ERR_INVALID_CRC (0x109) if either word's CRC-8 checksum
 *         (poly 0x31, init 0xFF) mismatches; outputs are untouched.
 *         Transport errors from the I2C layer otherwise; outputs untouched.
 * Callers must treat any non-ESP_OK result as "no new sample": never publish
 * or log the previous reading as fresh. Recovery is automatic on the next
 * successful read.
 */
esp_err_t sht45_read(float *temperature, float *humidity);

#ifdef __cplusplus
}
#endif
