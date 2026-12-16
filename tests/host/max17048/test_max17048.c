/* Host unit test for the PRODUCTION main/max17048.c diagnostic (ESP-IDF 6.x
 * I2C master API: driver/i2c_master.h, shared bus via main/app_i2c.h).
 *
 * What is exercised: the real max17048_probe()/max17048_read_reg() and the
 * pure max17048_decode_voltage()/max17048_decode_soc() from main/max17048.c,
 * compiled unchanged, with only the ESP-IDF platform layer stubbed
 * (tests/host/max17048/stubs). Every verdict below comes from the production
 * code's return value and outputs for fixed I2C scripts.
 *
 * Decode provenance (MAX17048 datasheet, user-supplied primary reference):
 *  - VCELL register 0x02, 16-bit MSB-first; bits 15..4 are the 12-bit ADC at
 *    1.25 mV/LSB. Nominal 4.20 V <-> raw 0xD200 (0xD20 = 3360 ticks).
 *  - SOC register 0x04, 16-bit MSB-first; MSB = integer %, LSB = 1/256 %.
 *    Nominal 100.0 % <-> raw 0x6400. Values above 100 % decode honestly
 *    (no silent clamp); the target report treats SOC as an estimate.
 *  - VERSION register 0x08, 16-bit MSB-first production version word.
 *  - No reset/quick-start/calibration/model-table/config writes exist in the
 *    production module: the only transmit primitive it uses is the
 *    register-pointer phase of i2c_master_transmit_receive. A plain
 *    i2c_master_transmit/receive call aborts this test (see backend).
 *
 * Build:  sh run.sh   (gcc, no SDK/hardware/network; exit 0 = all pass)
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "max17048.h"

/* ---- scriptable I2C stub backend (implemented below the tests) ---- */
void i2c_script_reset(void);
void i2c_script_probe(int retcode);
void i2c_script_tr(int retcode, uint8_t reg_want, const uint8_t read_bytes[2]);
extern uint16_t g_probe_addr;
extern uint8_t g_last_reg;
extern int g_last_rx_len;
extern int g_tr_count;
extern int32_t g_batt_var;
extern int g_batt_var_calls;

static int failures = 0;

#define CHECK(cond, ...)                                   \
  do {                                                     \
    if (!(cond)) {                                         \
      printf("FAIL %s:%d: ", __func__, __LINE__);          \
      printf(__VA_ARGS__);                                 \
      printf("\n");                                        \
      failures++;                                        \
    }                                                      \
  } while (0)

#define CHECK_CLOSE(got, want, tol)                                            \
  CHECK(fabsf((got) - (want)) <= (tol), "got %.5f want %.5f (tol %.5f)",      \
        (double)(got), (double)(want), (double)(tol))

static void test_decode_voltage_nominal(void) {
  /* 0xD200 -> (0xD20 = 3360) * 1.25 mV = 4.200 V. */
  CHECK_CLOSE(max17048_decode_voltage(0xD200), 4.200f, 0.001f);
}

static void test_decode_voltage_edges(void) {
  CHECK_CLOSE(max17048_decode_voltage(0x0000), 0.000f, 0.0005f);
  /* Full-scale raw: (0xFFF = 4095) * 1.25 mV = 5.11875 V (above any 1S
   * LiPo; decode stays honest, no clamp). */
  CHECK_CLOSE(max17048_decode_voltage(0xFFFF), 5.11875f, 0.001f);
  /* Low nibble is not part of the 12-bit ADC: 0xD20F == 0xD200. */
  CHECK_CLOSE(max17048_decode_voltage(0xD20F), 4.200f, 0.001f);
}

static void test_decode_soc(void) {
  CHECK_CLOSE(max17048_decode_soc(0x6400), 100.00f, 0.001f);
  CHECK_CLOSE(max17048_decode_soc(0x3200), 50.00f, 0.001f);
  CHECK_CLOSE(max17048_decode_soc(0x0000), 0.00f, 0.001f);
  CHECK_CLOSE(max17048_decode_soc(0x6480), 100.50f, 0.001f);
  /* Saturated raw decodes above 100 % honestly (estimate, never clamped). */
  CHECK(max17048_decode_soc(0xFFFF) > 100.0f, "saturated SOC clamped");
}

static void test_read_vcell_msb_first(void) {
  const uint8_t wire[2] = {0xD2, 0x00}; /* MSB first -> 0xD200 */
  uint16_t raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(0 /*ESP_OK*/, MAX17048_REG_VCELL, wire);
  CHECK(max17048_read_vcell_raw(&raw) == 0, "vcell read failed");
  CHECK(raw == 0xD200, "raw=0x%04X want 0xD200 (MSB-first)", raw);
  CHECK(g_last_reg == MAX17048_REG_VCELL, "reg=0x%02X want 0x02", g_last_reg);
  CHECK(g_last_rx_len == 2, "rx len=%d want 2", g_last_rx_len);
  CHECK_CLOSE(max17048_decode_voltage(raw), 4.200f, 0.001f);
}

static void test_read_soc(void) {
  const uint8_t wire[2] = {0x64, 0x00}; /* 0x6400 -> 100.0 % */
  uint16_t raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_SOC, wire);
  CHECK(max17048_read_soc_raw(&raw) == 0, "soc read failed");
  CHECK(raw == 0x6400, "raw=0x%04X want 0x6400", raw);
  CHECK(g_last_reg == MAX17048_REG_SOC, "reg=0x%02X want 0x04", g_last_reg);
  CHECK_CLOSE(max17048_decode_soc(raw), 100.0f, 0.001f);
}

static void test_read_version(void) {
  const uint8_t wire[2] = {0x00, 0x11}; /* production version word */
  uint16_t raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_VERSION, wire);
  CHECK(max17048_read_version_raw(&raw) == 0, "version read failed");
  CHECK(raw == 0x0011, "raw=0x%04X want 0x0011", raw);
  CHECK(g_last_reg == MAX17048_REG_VERSION, "reg=0x%02X want 0x08",
        g_last_reg);
}

static void test_probe_ok_uses_only_0x36(void) {
  i2c_script_reset();
  i2c_script_probe(0);
  CHECK(max17048_probe() == 0, "probe-ok failed");
  CHECK(g_probe_addr == 0x36, "probe addr=0x%02X want 0x36", g_probe_addr);
}

static void test_probe_fail_unavailable(void) {
  i2c_script_reset();
  i2c_script_probe(-1 /*ESP_FAIL*/);
  CHECK(max17048_probe() != 0, "probe-fail swallowed");
  CHECK(g_probe_addr == 0x36, "probe addr=0x%02X want 0x36", g_probe_addr);
}

static void test_register_transport_failure_untouched(void) {
  uint16_t raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(-1 /*ESP_FAIL*/, MAX17048_REG_VCELL, NULL);
  CHECK(max17048_read_vcell_raw(&raw) != 0, "vcell failure swallowed");
  CHECK(raw == 0xBEEF, "output touched on failure (0x%04X)", raw);

  raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(-1, MAX17048_REG_SOC, NULL);
  CHECK(max17048_read_soc_raw(&raw) != 0, "soc failure swallowed");
  CHECK(raw == 0xBEEF, "output touched on failure (0x%04X)", raw);

  raw = 0xBEEF;
  i2c_script_reset();
  i2c_script_tr(-1, MAX17048_REG_VERSION, NULL);
  CHECK(max17048_read_version_raw(&raw) != 0, "version failure swallowed");
  CHECK(raw == 0xBEEF, "output touched on failure (0x%04X)", raw);
}

static void test_null_args_rejected(void) {
  i2c_script_reset(); /* no traffic expected at all */
  CHECK(max17048_read_vcell_raw(NULL) == 0x102, "NULL vcell not rejected");
  CHECK(max17048_read_soc_raw(NULL) == 0x102, "NULL soc not rejected");
  CHECK(max17048_read_version_raw(NULL) == 0x102, "NULL version not rejected");
  CHECK(max17048_read_reg(MAX17048_REG_VCELL, NULL) == 0x102,
        "NULL reg not rejected");
  CHECK(g_tr_count == 0, "I2C traffic on NULL-arg call");
}

static void test_non_diagnostic_regs_refused(void) {
  /* MODE 0x06, CONFIG 0x0C, COMMAND 0xFE: never readable/writable here. */
  static const uint8_t kBad[] = {0x06, 0x0C, 0xFE, 0x00, 0xFF};
  for (size_t i = 0; i < sizeof(kBad); i++) {
    uint16_t raw = 0xBEEF;
    i2c_script_reset(); /* any bus use aborts the run */
    CHECK(max17048_read_reg(kBad[i], &raw) == 0x102,
          "reg 0x%02X not refused", kBad[i]);
    CHECK(raw == 0xBEEF, "output touched on refused reg");
    CHECK(g_tr_count == 0, "I2C traffic on refused reg 0x%02X", kBad[i]);
  }
}

static void test_diag_start_safe_without_scheduler(void) {
  /* Host stub refuses task creation; the call must be safe and side-effect
   * free (no I2C traffic, no crash), twice in a row. */
  i2c_script_reset();
  max17048_diag_start();
  max17048_diag_start();
  CHECK(g_tr_count == 0, "diag_start caused I2C traffic");
}

/* ---- production monitor: poll/snapshot/EEZ-variable publishing ---- */

static void test_initial_snapshot_invalid(void) {
  max17048_battery_t snap;
  CHECK(max17048_get_battery(NULL) == false, "NULL out not rejected");
  CHECK(max17048_get_battery(&snap) == true, "snapshot copy failed");
  CHECK(snap.valid == false, "initial snapshot must be invalid (n/a, never 0%%)");
  CHECK(snap.sample_seq == 0, "initial seq=%u want 0", snap.sample_seq);
  CHECK(g_batt_var_calls == 0, "EEZ var touched before any poll");
}

static void test_poll_failure_invalid_var_untouched(void) {
  const uint8_t ver[2] = {0x00, 0x11};
  const uint8_t soc[2] = {0x57, 0x80};
  max17048_battery_t out, snap;
  g_batt_var = -999; /* sentinel: must survive a failed poll */
  g_batt_var_calls = 0;
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_VERSION, ver);
  i2c_script_tr(-1 /*ESP_FAIL*/, MAX17048_REG_VCELL, NULL);
  i2c_script_tr(0, MAX17048_REG_SOC, soc);
  CHECK(max17048_poll_once(&out) != 0, "partial poll swallowed as success");
  CHECK(out.valid == false, "failed poll snapshot must be invalid");
  CHECK(out.last_err != 0, "failed poll must record last_err");
  CHECK(g_batt_var_calls == 0 && g_batt_var == -999,
        "EEZ var touched on failure (calls=%d val=%d)",
        g_batt_var_calls, g_batt_var);
  CHECK(max17048_get_battery(&snap) && snap.valid == false &&
            snap.last_err == out.last_err,
        "published snapshot not invalid after failure");
}

static void test_poll_success_publishes(void) {
  const uint8_t ver[2] = {0x00, 0x11};
  const uint8_t vc[2] = {0xC4, 0x00};  /* 0xC400 -> 3136 * 1.25 mV = 3.920 V */
  const uint8_t soc[2] = {0x57, 0x80}; /* 0x5780 -> 87.5 % */
  max17048_battery_t out, snap;
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_VERSION, ver);
  i2c_script_tr(0, MAX17048_REG_VCELL, vc);
  i2c_script_tr(0, MAX17048_REG_SOC, soc);
  CHECK(max17048_poll_once(&out) == 0, "full poll failed");
  CHECK(out.valid == true, "successful poll must be valid");
  CHECK_CLOSE(out.voltage_v, 3.920f, 0.001f);
  CHECK_CLOSE(out.soc_pct, 87.5f, 0.01f);
  CHECK(out.vcell_raw == 0xC400 && out.soc_raw == 0x5780 &&
            out.version_raw == 0x0011,
        "raw words wrong: %04X %04X %04X", out.version_raw, out.vcell_raw,
        out.soc_raw);
  CHECK(out.sample_seq >= 1, "seq not incremented");
  CHECK(g_batt_var_calls == 1 && g_batt_var == 88,
        "EEZ var: calls=%d val=%d want 1/88 (87.5%% rounded)",
        g_batt_var_calls, g_batt_var);
  CHECK(max17048_get_battery(&snap) && snap.valid == true &&
            snap.sample_seq == out.sample_seq,
        "published snapshot does not match poll result");
}

static void test_poll_soc_above_100_clamped_for_display(void) {
  const uint8_t ver[2] = {0x00, 0x11};
  const uint8_t vc[2] = {0xD2, 0x00};
  const uint8_t soc[2] = {0xFF, 0xFF}; /* decodes >100 % honestly */
  max17048_battery_t out;
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_VERSION, ver);
  i2c_script_tr(0, MAX17048_REG_VCELL, vc);
  i2c_script_tr(0, MAX17048_REG_SOC, soc);
  CHECK(max17048_poll_once(&out) == 0, "saturated poll failed");
  CHECK_CLOSE(out.voltage_v, 4.200f, 0.001f);
  CHECK(out.soc_pct > 100.0f, "snapshot SOC must stay honest (>100)");
  CHECK(g_batt_var == 100, "EEZ var must clamp to 100, got %d", g_batt_var);
}

static void test_poll_null_out_still_publishes(void) {
  const uint8_t ver[2] = {0x00, 0x11};
  const uint8_t vc[2] = {0xC4, 0x00};
  const uint8_t soc[2] = {0x32, 0x00}; /* 50.0 % */
  i2c_script_reset();
  i2c_script_tr(0, MAX17048_REG_VERSION, ver);
  i2c_script_tr(0, MAX17048_REG_VCELL, vc);
  i2c_script_tr(0, MAX17048_REG_SOC, soc);
  CHECK(max17048_poll_once(NULL) == 0, "NULL-out poll failed");
  CHECK(g_batt_var == 50, "EEZ var=%d want 50", g_batt_var);
}

static void test_monitor_start_safe_without_scheduler(void) {
  i2c_script_reset();
  max17048_monitor_start();
  max17048_monitor_start();
  CHECK(g_tr_count == 0, "monitor_start caused I2C traffic");
}

int main(void) {
  test_decode_voltage_nominal();
  test_decode_voltage_edges();
  test_decode_soc();
  test_read_vcell_msb_first();
  test_read_soc();
  test_read_version();
  test_probe_ok_uses_only_0x36();
  test_probe_fail_unavailable();
  test_register_transport_failure_untouched();
  test_null_args_rejected();
  test_non_diagnostic_regs_refused();
  test_diag_start_safe_without_scheduler();
  test_initial_snapshot_invalid();
  test_poll_failure_invalid_var_untouched();
  test_poll_success_publishes();
  test_poll_soc_above_100_clamped_for_display();
  test_poll_null_out_still_publishes();
  test_monitor_start_safe_without_scheduler();
  if (failures == 0) {
    printf("max17048 host tests: ALL PASS\n");
    return 0;
  }
  printf("max17048 host tests: %d FAILURES\n", failures);
  return 1;
}

/* ================= scriptable I2C stub backend ================= */

#include "app_i2c.h"
#include "driver/i2c_master.h"

typedef enum { OP_PROBE, OP_TR } op_t;

#define MAX_STEPS 8
static struct {
  op_t op;
  int retcode;
  uint8_t reg_want;
  uint8_t readback[2];
  int has_readback;
} g_steps[MAX_STEPS];
static int g_nsteps;
static int g_step_idx;
uint16_t g_probe_addr;
uint8_t g_last_reg;
int g_last_rx_len;
int g_tr_count;

void i2c_script_reset(void) {
  g_nsteps = 0;
  g_step_idx = 0;
  g_probe_addr = 0;
  g_last_reg = 0;
  g_last_rx_len = 0;
  g_tr_count = 0;
}

void i2c_script_probe(int retcode) {
  if (g_nsteps >= MAX_STEPS) {
    fprintf(stderr, "script overflow\n");
    exit(2);
  }
  g_steps[g_nsteps].op = OP_PROBE;
  g_steps[g_nsteps].retcode = retcode;
  g_nsteps++;
}

void i2c_script_tr(int retcode, uint8_t reg_want, const uint8_t read_bytes[2]) {
  if (g_nsteps >= MAX_STEPS) {
    fprintf(stderr, "script overflow\n");
    exit(2);
  }
  g_steps[g_nsteps].op = OP_TR;
  g_steps[g_nsteps].retcode = retcode;
  g_steps[g_nsteps].reg_want = reg_want;
  if (read_bytes) {
    memcpy(g_steps[g_nsteps].readback, read_bytes, 2);
    g_steps[g_nsteps].has_readback = 1;
  } else {
    g_steps[g_nsteps].has_readback = 0;
  }
  g_nsteps++;
}

static int take_step(op_t want) {
  if (g_step_idx >= g_nsteps || g_steps[g_step_idx].op != want) {
    fprintf(stderr, "script underflow/wrong op (want %d idx %d/%d)\n", want,
            g_step_idx, g_nsteps);
    exit(3);
  }
  return g_step_idx++;
}

/* --- stub implementations of the I2C master API used by max17048.c --- */

int32_t g_batt_var;
int g_batt_var_calls;

void set_var_battery_percentage(int32_t value) {
  g_batt_var = value;
  g_batt_var_calls++;
}

esp_err_t app_i2c_init(void) { return ESP_OK; }
i2c_master_bus_handle_t app_i2c_bus(void) { return (void *)0x1; }

int i2c_new_master_bus(const i2c_master_bus_config_t *bus_config,
                       i2c_master_bus_handle_t *ret_bus_handle) {
  (void)bus_config;
  *ret_bus_handle = (void *)0x1;
  return ESP_OK;
}

int i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle,
                              const i2c_device_config_t *dev_config,
                              i2c_master_dev_handle_t *ret_handle) {
  (void)bus_handle;
  if (dev_config->device_address != MAX17048_I2C_ADDR) {
    fprintf(stderr, "unexpected device address 0x%02X (want 0x36)\n",
            dev_config->device_address);
    exit(4);
  }
  *ret_handle = (void *)0x2;
  return ESP_OK;
}

int i2c_master_transmit(i2c_master_dev_handle_t i2c_dev,
                        const uint8_t *write_buffer, size_t write_size,
                        int xfer_timeout_ms) {
  (void)i2c_dev;
  (void)write_buffer;
  (void)write_size;
  (void)xfer_timeout_ms;
  fprintf(stderr, "FAIL: plain i2c_master_transmit called (a write outside "
                  "the read-only contract)\n");
  exit(5);
}

int i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t *read_buffer,
                       size_t read_size, int xfer_timeout_ms) {
  (void)i2c_dev;
  (void)read_buffer;
  (void)read_size;
  (void)xfer_timeout_ms;
  fprintf(stderr, "FAIL: plain i2c_master_receive called (unexpected phase)\n");
  exit(5);
}

int i2c_master_transmit_receive(i2c_master_dev_handle_t i2c_dev,
                                const uint8_t *write_buffer, size_t write_size,
                                uint8_t *read_buffer, size_t read_size,
                                int xfer_timeout_ms) {
  (void)i2c_dev;
  (void)xfer_timeout_ms;
  int i = take_step(OP_TR);
  g_tr_count++;
  if (write_size != 1) {
    fprintf(stderr, "unexpected write_size %d (want 1 reg byte)\n",
            (int)write_size);
    exit(4);
  }
  g_last_reg = write_buffer[0];
  if (g_last_reg != g_steps[i].reg_want) {
    fprintf(stderr, "unexpected reg 0x%02X (want 0x%02X)\n", g_last_reg,
            g_steps[i].reg_want);
    exit(4);
  }
  if (g_steps[i].retcode != 0)
    return g_steps[i].retcode;
  if (read_size != 2) {
    fprintf(stderr, "unexpected read_size %d (want 2)\n", (int)read_size);
    exit(4);
  }
  read_buffer[0] = g_steps[i].readback[0];
  read_buffer[1] = g_steps[i].readback[1];
  g_last_rx_len = (int)read_size;
  return 0;
}

int i2c_master_probe(i2c_master_bus_handle_t bus_handle, uint16_t address,
                     int xfer_timeout_ms) {
  (void)bus_handle;
  (void)xfer_timeout_ms;
  int i = take_step(OP_PROBE);
  g_probe_addr = address;
  return g_steps[i].retcode;
}
