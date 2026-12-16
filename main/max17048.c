#include "max17048.h"

#include "app_i2c.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vars.h" // EEZ battery_percentage variable (set_var_battery_percentage)

static const char *TAG = "MAX17048";

// Device handle on the shared I2C0 bus; added lazily like SHT45/PCF8563.
// Never recreates or resets the bus itself.
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_diag_started = false;
static bool s_monitor_started = false;

// Latest published snapshot (single writer: the monitor task, or the
// caller of max17048_poll_once on a bench). Readers copy under the mux;
// the copy never blocks on I2C. Initially invalid, so a device without
// the optional gauge shows "n/a", never 0 %.
static max17048_battery_t s_battery = {.valid = false,
                                       .last_err = ESP_ERR_INVALID_STATE};
static portMUX_TYPE s_battery_mux = portMUX_INITIALIZER_UNLOCKED;

static void max17048_publish(const max17048_battery_t *snap) {
  portENTER_CRITICAL(&s_battery_mux);
  s_battery = *snap;
  portEXIT_CRITICAL(&s_battery_mux);
}

static esp_err_t max17048_dev(void) {
  if (s_dev != NULL)
    return ESP_OK;
  ESP_RETURN_ON_ERROR(app_i2c_init(), TAG, "shared I2C bus unavailable");
  const i2c_device_config_t dev_cfg = {
      .dev_addr_length = I2C_ADDR_BIT_LEN_7,
      .device_address = MAX17048_I2C_ADDR,
      .scl_speed_hz = APP_I2C_CLK_HZ,
  };
  ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(app_i2c_bus(), &dev_cfg, &s_dev),
                      TAG, "add MAX17048 device failed");
  return ESP_OK;
}

float max17048_decode_voltage(uint16_t raw) {
  // Datasheet VCELL: 12-bit result in bits 15..4, 1.25 mV per LSB.
  return (float)(raw >> 4) * 0.00125f;
}

float max17048_decode_soc(uint16_t raw) {
  // Datasheet SOC: MSB = integer %, LSB = 1/256 %. An estimate, not a
  // precision claim; compare against the multimeter voltage on target.
  return (float)raw / 256.0f;
}

esp_err_t max17048_probe(void) {
  ESP_RETURN_ON_ERROR(app_i2c_init(), TAG, "shared I2C bus unavailable");
  esp_err_t ret = i2c_master_probe(app_i2c_bus(), MAX17048_I2C_ADDR,
                                   MAX17048_XFER_TIMEOUT_MS);
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "probe 0x%02X failed: %s (gauge unavailable, never 0%%)",
             MAX17048_I2C_ADDR, esp_err_to_name(ret));
  }
  return ret;
}

esp_err_t max17048_read_reg(uint8_t reg, uint16_t *raw_out) {
  if (raw_out == NULL)
    return ESP_ERR_INVALID_ARG;
  // Only the three read-only diagnostic registers are permitted. Anything
  // else (MODE/CONFIG/COMMAND/quick-start/model table) is refused so this
  // module can never issue a configuration write.
  if (reg != MAX17048_REG_VCELL && reg != MAX17048_REG_SOC &&
      reg != MAX17048_REG_VERSION)
    return ESP_ERR_INVALID_ARG;
  ESP_RETURN_ON_ERROR(max17048_dev(), TAG, "MAX17048 device unavailable");
  uint8_t buf[2] = {0, 0};
  esp_err_t ret = i2c_master_transmit_receive(s_dev, &reg, sizeof(reg), buf,
                                              sizeof(buf),
                                              MAX17048_XFER_TIMEOUT_MS);
  if (ret != ESP_OK) {
    ESP_LOGW(TAG, "reg 0x%02X read failed: %s (kept unavailable, never 0)",
             reg, esp_err_to_name(ret));
    return ret;
  }
  // Manufacturer byte order: MSB first.
  *raw_out = (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
  return ESP_OK;
}

esp_err_t max17048_read_vcell_raw(uint16_t *raw_out) {
  return max17048_read_reg(MAX17048_REG_VCELL, raw_out);
}

esp_err_t max17048_read_soc_raw(uint16_t *raw_out) {
  return max17048_read_reg(MAX17048_REG_SOC, raw_out);
}

esp_err_t max17048_read_version_raw(uint16_t *raw_out) {
  return max17048_read_reg(MAX17048_REG_VERSION, raw_out);
}

// Bounded read-only diagnostic in its own FreeRTOS task: probe once, then up
// to MAX17048_DIAG_SAMPLES samples at 1 Hz. Every sample reports raw words,
// decoded voltage/SOC, and the per-register esp_err. An ACK alone is never
// claimed as correct measurement. This task never takes the LVGL lock, never
// calls set_var_battery_percentage, and never writes NVS/storage/registers.
static void max17048_diag_task(void *arg) {
  (void)arg;
  ESP_LOGI(TAG, "diag start: probe 0x%02X only, %d samples at 1 Hz (read-only)",
           MAX17048_I2C_ADDR, MAX17048_DIAG_SAMPLES);
  if (max17048_probe() != ESP_OK) {
    ESP_LOGW(TAG, "diag: device not acknowledging; battery stays unavailable");
    vTaskDelete(NULL);
    return;
  }
  ESP_LOGI(TAG, "diag: probe ACK at 0x%02X (ACK only, not measurement proof)",
           MAX17048_I2C_ADDR);
  for (int i = 0; i < MAX17048_DIAG_SAMPLES; i++) {
    uint16_t version = 0, vcell = 0, soc = 0;
    esp_err_t r_ver = max17048_read_version_raw(&version);
    esp_err_t r_cell = max17048_read_vcell_raw(&vcell);
    esp_err_t r_soc = max17048_read_soc_raw(&soc);
    if (r_ver == ESP_OK && r_cell == ESP_OK && r_soc == ESP_OK) {
      ESP_LOGI(TAG, "diag #%d: VERSION=0x%04X VCELL=0x%04X -> %.3f V "
                    "SOC=0x%04X -> %.2f %% (SOC is an estimate)",
               i + 1, version, vcell, max17048_decode_voltage(vcell), soc,
               max17048_decode_soc(soc));
    } else {
      ESP_LOGW(TAG, "diag #%d: VERSION=0x%04X(%s) VCELL=0x%04X(%s) "
                    "SOC=0x%04X(%s); failed fields unavailable",
               i + 1, version, esp_err_to_name(r_ver), vcell,
               esp_err_to_name(r_cell), soc, esp_err_to_name(r_soc));
    }
    vTaskDelay(pdMS_TO_TICKS(MAX17048_DIAG_PERIOD_MS));
  }
  ESP_LOGI(TAG, "diag done: %d samples; battery UI unchanged (still n/a)",
           MAX17048_DIAG_SAMPLES);
  vTaskDelete(NULL);
}

void max17048_diag_start(void) {
  if (s_diag_started)
    return;
  s_diag_started = true;
  if (xTaskCreate(max17048_diag_task, "max17048_diag", 3072, NULL, 4, NULL) !=
      1) {
    ESP_LOGE(TAG, "diag task not started");
    s_diag_started = false;
  }
}

// Production poll (see max17048.h). All three registers are attempted so a
// partial failure reports the first error while the snapshot still goes
// explicitly invalid as a whole: a voltage without a trustworthy SOC (or
// vice versa) is not a valid battery reading.
esp_err_t max17048_poll_once(max17048_battery_t *out) {
  uint16_t version = 0, vcell = 0, soc = 0;
  esp_err_t e_ver = max17048_read_version_raw(&version);
  esp_err_t e_cell = max17048_read_vcell_raw(&vcell);
  esp_err_t e_soc = max17048_read_soc_raw(&soc);
  esp_err_t err = e_ver != ESP_OK ? e_ver : (e_cell != ESP_OK ? e_cell : e_soc);

  if (err != ESP_OK) {
    max17048_battery_t snap;
    portENTER_CRITICAL(&s_battery_mux);
    snap = s_battery;
    portEXIT_CRITICAL(&s_battery_mux);
    snap.valid = false;
    snap.last_err = err;
    max17048_publish(&snap);
    if (out != NULL)
      *out = snap;
    return err;
  }

  max17048_battery_t snap = {
      .valid = true,
      .voltage_v = max17048_decode_voltage(vcell),
      .soc_pct = max17048_decode_soc(soc),
      .version_raw = version,
      .vcell_raw = vcell,
      .soc_raw = soc,
      .last_err = ESP_OK,
      .sample_seq = 0,
  };
  portENTER_CRITICAL(&s_battery_mux);
  snap.sample_seq = s_battery.sample_seq + 1;
  portEXIT_CRITICAL(&s_battery_mux);
  max17048_publish(&snap);

  // EEZ percentage variable: rounded, clamped to the displayable 0..100
  // range. The snapshot keeps the honest decoded estimate. This plain
  // setter is the same pattern the sensor/storage producers use; the
  // theme layer decides visibility from snapshot.valid, so the stale
  // variable value is never shown while the gauge is unavailable.
  int32_t pct = (int32_t)(snap.soc_pct + 0.5f);
  if (pct < 0)
    pct = 0;
  if (pct > 100)
    pct = 100;
  set_var_battery_percentage(pct);

  if (out != NULL)
    *out = snap;
  return ESP_OK;
}

bool max17048_get_battery(max17048_battery_t *out) {
  if (out == NULL)
    return false;
  portENTER_CRITICAL(&s_battery_mux);
  *out = s_battery;
  portEXIT_CRITICAL(&s_battery_mux);
  return true;
}

// Production monitor: own task, periodic poll, no UI-thread or timer work.
// Logs only on availability transitions and on each valid sample's change
// of integer percent, so an absent optional gauge stays quiet after the
// first notice. Failures never touch the EEZ variable (see poll_once).
static void max17048_monitor_task(void *arg) {
  (void)arg;
  bool last_valid = false;
  int32_t last_pct = -1;
  ESP_LOGI(TAG, "monitor start: MAX17048 optional, poll every %d ms",
           MAX17048_MONITOR_PERIOD_MS);
  for (;;) {
    max17048_battery_t snap;
    esp_err_t err = max17048_poll_once(&snap);
    if (err == ESP_OK) {
      int32_t pct = (int32_t)(snap.soc_pct + 0.5f);
      if (pct < 0)
        pct = 0;
      if (pct > 100)
        pct = 100;
      if (!last_valid || pct != last_pct)
        ESP_LOGI(TAG, "battery: %.3f V, %.2f %% (estimate)",
                 (double)snap.voltage_v, (double)snap.soc_pct);
      last_valid = true;
      last_pct = pct;
    } else if (last_valid) {
      ESP_LOGW(TAG, "battery unavailable: %s (display n/a, never 0 %%)",
               esp_err_to_name(err));
      last_valid = false;
      last_pct = -1;
    }
    vTaskDelay(pdMS_TO_TICKS(MAX17048_MONITOR_PERIOD_MS));
  }
}

void max17048_monitor_start(void) {
  if (s_monitor_started)
    return;
  s_monitor_started = true;
  if (xTaskCreate(max17048_monitor_task, "max17048_mon", 3072, NULL, 4,
                  NULL) != 1) {
    ESP_LOGE(TAG, "monitor task not started");
    s_monitor_started = false;
  }
}
