#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// MAX17048 1S LiPo fuel gauge on the shared I2C0 bus (SCL20/SDA19).
// Read-only diagnostic: probe + VERSION/VCELL/SOC reads. No reset,
// quick-start, calibration, model-table, or configuration writes exist here.
#define MAX17048_I2C_ADDR 0x36

// Register map (MAX17048 datasheet; all 16-bit, MSB first on the wire).
#define MAX17048_REG_VCELL 0x02
#define MAX17048_REG_SOC 0x04
#define MAX17048_REG_VERSION 0x08

// Bounded per-transaction timeout, same 100 ms budget as SHT45/PCF8563.
#define MAX17048_XFER_TIMEOUT_MS 100

// Bounded self-terminating diagnostic: 60 samples at 1 Hz, then the task
// deletes itself. Read-only; never touches UI vars, NVS, or recordings.
#define MAX17048_DIAG_SAMPLES 60
#define MAX17048_DIAG_PERIOD_MS 1000

// Production monitoring: one full poll every 10 s in its own task. The
// MAX17048 is OPTIONAL hardware: with no gauge fitted (or an I2C failure)
// the snapshot stays explicitly invalid and the UI shows "n/a" — a failed
// sensor is missing data, never a fabricated 0 %.
#define MAX17048_MONITOR_PERIOD_MS 10000

// Latest battery snapshot. Written only by the monitor task / poll caller;
// safe to copy from any task via max17048_get_battery(). `valid` is true
// only after a fully successful VERSION+VCELL+SOC poll; voltage/soc then
// hold that poll's decoded values (soc_pct is the gauge's honest estimate
// and may exceed 100.0 before display clamping). When valid is false,
// voltage/soc are stale-or-zero diagnostics and MUST NOT be displayed.
typedef struct {
  bool valid;
  float voltage_v;
  float soc_pct;
  uint16_t version_raw;
  uint16_t vcell_raw;
  uint16_t soc_raw;
  esp_err_t last_err;
  uint32_t sample_seq;
} max17048_battery_t;

// Decode a raw VCELL word to volts: 12-bit ADC in bits 15..4, 1.25 mV/LSB.
// (Equivalent to raw * 78.125 uV when the low nibble is zero.)
float max17048_decode_voltage(uint16_t raw);

// Decode a raw SOC word to percent: MSB = integer %, LSB = 1/256 %.
float max17048_decode_soc(uint16_t raw);

// Probe only address 0x36 with a bounded timeout. ESP_OK = ACK.
// Any other result means "not acknowledging" (or bus error); the caller must
// treat the gauge as unavailable, never as 0%.
esp_err_t max17048_probe(void);

// Read one 16-bit register MSB-first. Outputs untouched on any failure.
esp_err_t max17048_read_reg(uint8_t reg, uint16_t *raw_out);

// Convenience readers. Outputs untouched on any failure.
esp_err_t max17048_read_vcell_raw(uint16_t *raw_out);
esp_err_t max17048_read_soc_raw(uint16_t *raw_out);
esp_err_t max17048_read_version_raw(uint16_t *raw_out);

// Start the bounded read-only diagnostic task (own FreeRTOS task, never a
// LVGL/timer callback). Safe to call once after the shared bus exists;
// extra calls are ignored. Never updates the UI battery variable.
void max17048_diag_start(void);

// One full monitor poll: VERSION+VCELL+SOC reads on the shared bus.
// On success: publishes a valid snapshot and the clamped integer percent
// to the EEZ battery_percentage variable. On any failure: publishes an
// explicitly invalid snapshot (last_err set) and leaves the EEZ variable
// untouched, so the UI falls back to "n/a" instead of a fabricated 0 %.
// `out` may be NULL. Returns ESP_OK only for a complete successful poll.
esp_err_t max17048_poll_once(max17048_battery_t *out);

// Copy the latest snapshot. Returns false only for a NULL out pointer;
// check snapshot->valid for sensor availability (no hardware fitted and
// never-polled both read valid=false). Never blocks on I2C.
bool max17048_get_battery(max17048_battery_t *out);

// Start the production monitoring task (own FreeRTOS task, never a
// LVGL/timer callback): polls every MAX17048_MONITOR_PERIOD_MS forever,
// retrying silently when the optional gauge is absent. Safe to call once
// after the shared bus exists; extra calls are ignored.
void max17048_monitor_start(void);

#ifdef __cplusplus
}
#endif
