#include "sht45.h"
#include "app_i2c.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "SHT45";

// SHT45 command: high repeatability measurement, no clock stretching
#define SHT45_CMD_MEASURE_HIGH 0xFD

// Per-transaction timeout, same 100 ms budget as the legacy-driver version.
#define SHT45_XFER_TIMEOUT_MS 100

// Device handle on the shared I2C0 bus; added lazily so unit tests and the
// sensor task both go through the same ensure path.
static i2c_master_dev_handle_t s_dev = NULL;

static esp_err_t sht45_dev(void) {
  if (s_dev != NULL)
    return ESP_OK;
  ESP_RETURN_ON_ERROR(app_i2c_init(), TAG, "shared I2C bus unavailable");
  const i2c_device_config_t dev_cfg = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = SHT45_I2C_ADDR,
      .scl_speed_hz = APP_I2C_CLK_HZ,
  };
  ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(app_i2c_bus(), &dev_cfg, &s_dev),
                      TAG, "add SHT45 device failed");
  return ESP_OK;
}

/**
 * CRC-8/SMBUS checksum over the two data bytes of one SHT4x word, per the
 * Sensirion SHT4x datasheet checksum specification (also documented in the
 * SHT3x datasheet and enforced by Sensirion's official SHT4x driver):
 * polynomial 0x31 (x^8 + x^5 + x^4 + 1), initialization 0xFF, no reflection,
 * no final XOR. Returns the expected checksum byte.
 */
static uint8_t sht45_crc8(const uint8_t *data) {
  uint8_t crc = 0xFF;
  for (int i = 0; i < 2; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x31) : (uint8_t)(crc << 1);
    }
  }
  return crc;
}

esp_err_t sht45_init(void) {
  ESP_RETURN_ON_ERROR(sht45_dev(), TAG, "SHT45 device unavailable");
  // Probe the sensor to verify it's reachable.
  esp_err_t ret =
      i2c_master_probe(app_i2c_bus(), SHT45_I2C_ADDR, SHT45_XFER_TIMEOUT_MS);

  if (ret == ESP_OK) {
    ESP_LOGI(TAG, "SHT45 found at I2C address 0x%02X", SHT45_I2C_ADDR);
  } else {
    ESP_LOGE(TAG, "SHT45 not found: %s", esp_err_to_name(ret));
  }
  return ret;
}

esp_err_t sht45_read(float *temperature, float *humidity) {
  if (!temperature || !humidity)
    return ESP_ERR_INVALID_ARG;

  ESP_RETURN_ON_ERROR(sht45_dev(), TAG, "SHT45 device unavailable");

  // Send measurement command.
  uint8_t cmd = SHT45_CMD_MEASURE_HIGH;
  esp_err_t ret =
      i2c_master_transmit(s_dev, &cmd, sizeof(cmd), SHT45_XFER_TIMEOUT_MS);
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to send measure command: %s",
             esp_err_to_name(ret));
    return ret;
  }
  int64_t t_cmd_us = esp_timer_get_time();

  // SHT4x high-repeatability measurement duration (datasheet Table 5,
  // tMEAS,h): typ 6.9 ms, max 8.3 ms (characterized at -40 C / 1.08 V); an
  // unready sensor NACKs the read header, surfacing as INVALID_RESPONSE.
  // At CONFIG_FREERTOS_HZ=100 one tick is a 10 ms quantum and vTaskDelay(1)
  // only waits for the next tick boundary (0-10 ms elapsed), which does NOT
  // guarantee the conversion. Two ticks always elapse >=10 ms (10-20 ms),
  // covering the worst-case 8.3 ms with margin.
  // Tick-count trap (do not "simplify"): the SMP kernel's pdMS_TO_TICKS
  // truncates ((ms*HZ)/1000), so pdMS_TO_TICKS(15) is 1 tick, not 2 — the
  // previous 15 ms value never fixed the 1-tick defect it meant to fix
  // (device-measured sub-8 ms premature reads). pdMS_TO_TICKS(20) is 2
  // ticks under both truncating and ceiling formulations.
  vTaskDelay(pdMS_TO_TICKS(20));

  // Read 6 bytes: T_MSB, T_LSB, T_CRC, RH_MSB, RH_LSB, RH_CRC
  uint8_t data[6] = {0};
  ret = i2c_master_receive(s_dev, data, sizeof(data), SHT45_XFER_TIMEOUT_MS);
  int64_t t_read_us = esp_timer_get_time();
  int64_t cmd_read_us = (t_cmd_us != 0) ? (t_read_us - t_cmd_us) : -1;
  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to read data: %s (cmd-to-read %lld us)",
             esp_err_to_name(ret), (long long)cmd_read_us);
    return ret;
  }

  // Convert raw values (SHT4x datasheet conversion formulas, matching the
  // official Sensirion SHT4x driver signalTemperature/signalHumidity).
  uint16_t t_raw = ((uint16_t)data[0] << 8) | data[1];
  uint16_t rh_raw = ((uint16_t)data[3] << 8) | data[4];

  // Validate both checksums before publishing anything. A single bad CRC
  // rejects the whole sample; outputs are left untouched on failure.
  if (sht45_crc8(&data[0]) != data[2]) {
    ESP_LOGE(TAG, "Temperature CRC mismatch (got 0x%02X, want 0x%02X, cmd-to-read %lld us)",
             data[2], sht45_crc8(&data[0]), (long long)cmd_read_us);
    return ESP_ERR_INVALID_CRC;
  }
  if (sht45_crc8(&data[3]) != data[5]) {
    ESP_LOGE(TAG, "Humidity CRC mismatch (got 0x%02X, want 0x%02X, cmd-to-read %lld us)",
             data[5], sht45_crc8(&data[3]), (long long)cmd_read_us);
    return ESP_ERR_INVALID_CRC;
  }

  *temperature = -45.0f + 175.0f * ((float)t_raw / 65535.0f);
  // Datasheet: RH = -6 + 125 * raw / 65535. Values outside 0-100% are
  // physically meaningless, so clamp (matches Sensirion example usage).
  *humidity = -6.0f + 125.0f * ((float)rh_raw / 65535.0f);

  // Clamp humidity to valid range
  if (*humidity < 0.0f)
    *humidity = 0.0f;
  if (*humidity > 100.0f)
    *humidity = 100.0f;

  ESP_LOGD(TAG, "T=%.2f°C  RH=%.2f%% (cmd-to-read %lld us)", *temperature,
           *humidity, (long long)cmd_read_us);
  return ESP_OK;
}
