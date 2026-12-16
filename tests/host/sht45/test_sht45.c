/* Host unit test for the PRODUCTION main/sht45.c driver (ESP-IDF 6.x I2C
 * master API: driver/i2c_master.h, shared bus via main/app_i2c.h).
 *
 * What is exercised: the real sht45_read()/sht45_init() from main/sht45.c,
 * compiled unchanged, with only the ESP-IDF platform layer stubbed
 * (tests/host/sht45/stubs). No Python or duplicate-CRC oracle is involved:
 * every verdict below comes from the production code's return value and
 * outputs for fixed I2C scripts.
 *
 * Vector provenance (CRC-8, poly 0x31, init 0xFF, no reflect, xorout 0):
 *  - Parameters per Sensirion SHT4x/SHT3x datasheet checksum specification and
 *    Sensirion's official SHT4x driver (CRC-checked getUInt16 per word).
 *  - Cross-checked against two Sensirion-published examples reproduced by the
 *    same parameters: data 0xBEEF -> CRC 0x92, data 0x0000 -> CRC 0x81.
 *  - Frame CRC bytes below were generated offline with those parameters;
 *    expected temperatures/humidities are datasheet-formula literals
 *    (T = -45 + 175*ticks/65535, RH = clamp(-6 + 125*ticks/65535, 0, 100))
 *    evaluated to 6 decimals, asserted here with +/-0.01 tolerance.
 *
 * Build:  gcc -std=c99 -Wall -Wextra -I stubs -I stubs/driver \
 *             -I ../../../main ../../../main/sht45.c test_sht45.c -o test_sht45 -lm
 * Run:    ./test_sht45   (exit 0 = all pass)
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sht45.h"
#include "freertos/FreeRTOS.h"

/* ---- scriptable I2C stub backend (implemented below the tests) ---- */
void i2c_script_reset(void);
/* Queue the outcome of the next probe/transmit/receive call. Receive also
 * carries the bytes the read phase returns. */
void i2c_script_probe(int retcode);
void i2c_script_transmit(int retcode);
void i2c_script_receive(int retcode, const uint8_t *read_bytes, int nread);
/* Payload of the most recent transmit, and size of the most recent receive. */
extern uint8_t g_tx_bytes[16];
extern int g_tx_len;
extern int g_last_rx_len;

static int failures = 0;

int64_t host_stub_fake_us = 0;
unsigned int host_stub_last_delay_ticks = 0;

#define CHECK(cond, ...)                                   \
  do {                                                     \
    if (!(cond)) {                                         \
      printf("FAIL %s:%d: ", __func__, __LINE__);          \
      printf(__VA_ARGS__);                                 \
      printf("\n");                                        \
      failures++;                                        \
    }                                                      \
  } while (0)

#define CHECK_CLOSE(got, want)                                             \
  CHECK(fabsf((got) - (want)) <= 0.01f, "got %.4f want %.4f", (double)(got), \
        (double)(want))

/* Nominal valid frame: T=0x6666 crc 0x93 (->25.0 C), H=0x72B0 crc 0xDC (->50.0 %). */
static const uint8_t kNominal[6] = {0x66, 0x66, 0x93, 0x72, 0xB0, 0xDC};

static void prime_measure_ok(const uint8_t frame[6]) {
  i2c_script_reset();
  i2c_script_transmit(0 /*ESP_OK*/);             /* command phase */
  i2c_script_receive(0 /*ESP_OK*/, frame, 6);    /* read phase */
}

static void test_valid_nominal(void) {
  float t = -999.0f, h = -999.0f;
  prime_measure_ok(kNominal);
  esp_err_t r = sht45_read(&t, &h);
  CHECK(r == 0, "ret=%d", r);
  CHECK_CLOSE(t, 25.0f);
  CHECK_CLOSE(h, 50.0f);
  /* Command actually sent on the wire: single-byte 0xFD measure command,
   * followed by a 6-byte read. */
  CHECK(g_tx_len == 1 && g_tx_bytes[0] == 0xFD,
        "command wrong (len=%d byte=0x%02X)", g_tx_len,
        g_tx_len > 0 ? g_tx_bytes[0] : 0);
  CHECK(g_last_rx_len == 6, "read len=%d want 6", g_last_rx_len);
}

static void test_temp_crc_rejected(void) {
  uint8_t bad[6];
  memcpy(bad, kNominal, 6);
  bad[2] ^= 0xFF; /* corrupt temperature checksum */
  float t = -999.0f, h = -999.0f;
  prime_measure_ok(bad);
  esp_err_t r = sht45_read(&t, &h);
  CHECK(r == 0x109, "ret=0x%X want ESP_ERR_INVALID_CRC", r);
  CHECK(t == -999.0f && h == -999.0f, "outputs touched on CRC failure");
}

static void test_humidity_crc_rejected(void) {
  uint8_t bad[6];
  memcpy(bad, kNominal, 6);
  bad[5] ^= 0x01; /* corrupt humidity checksum */
  float t = -999.0f, h = -999.0f;
  prime_measure_ok(bad);
  esp_err_t r = sht45_read(&t, &h);
  CHECK(r == 0x109, "ret=0x%X want ESP_ERR_INVALID_CRC", r);
  CHECK(t == -999.0f && h == -999.0f, "outputs touched on CRC failure");
}

static void test_both_crc_rejected_independently(void) {
  /* Each word is checked on its own: corrupt each in isolation across runs. */
  uint8_t bad_t[6], bad_h[6];
  memcpy(bad_t, kNominal, 6);
  memcpy(bad_h, kNominal, 6);
  bad_t[2] ^= 0x40;
  bad_h[5] ^= 0x40;
  float t, h;
  t = h = -999.0f;
  prime_measure_ok(bad_t);
  CHECK(sht45_read(&t, &h) == 0x109, "temp-only corruption not rejected");
  t = h = -999.0f;
  prime_measure_ok(bad_h);
  CHECK(sht45_read(&t, &h) == 0x109, "humidity-only corruption not rejected");
}

static void test_transport_failure_command_phase(void) {
  float t = -999.0f, h = -999.0f;
  i2c_script_reset();
  i2c_script_transmit(-1 /*ESP_FAIL*/);
  esp_err_t r = sht45_read(&t, &h);
  CHECK(r != 0, "transport failure swallowed");
  CHECK(t == -999.0f && h == -999.0f, "outputs touched on transport failure");
}

static void test_transport_failure_read_phase(void) {
  float t = -999.0f, h = -999.0f;
  i2c_script_reset();
  i2c_script_transmit(0);
  i2c_script_receive(-1 /*ESP_FAIL*/, NULL, 0);
  esp_err_t r = sht45_read(&t, &h);
  CHECK(r != 0, "read-phase failure swallowed");
  CHECK(t == -999.0f && h == -999.0f, "outputs touched on read failure");
}

static void test_humidity_clamps(void) {
  /* Raw 0xFFFF -> 119 % -> clamped to 100. Ticks 0x7FFF -> ~42.499 C. */
  const uint8_t hi[6] = {0x7F, 0xFF, 0x8F, 0xFF, 0xFF, 0xAC};
  float t = -999.0f, h = -999.0f;
  prime_measure_ok(hi);
  CHECK(sht45_read(&t, &h) == 0, "clamp-high frame rejected");
  CHECK_CLOSE(t, 42.498665f);
  CHECK_CLOSE(h, 100.0f);
  /* Raw 0x0000 -> -6 % -> clamped to 0; T raw 0 -> -45 C. */
  const uint8_t lo[6] = {0x00, 0x00, 0x81, 0x00, 0x00, 0x81};
  t = h = -999.0f;
  prime_measure_ok(lo);
  CHECK(sht45_read(&t, &h) == 0, "clamp-low frame rejected");
  CHECK_CLOSE(t, -45.0f);
  CHECK_CLOSE(h, 0.0f);
}

static void test_null_args_rejected(void) {
  float v = 1.0f;
  prime_measure_ok(kNominal);
  CHECK(sht45_read(NULL, &v) == 0x102, "NULL temp not rejected");
  prime_measure_ok(kNominal);
  CHECK(sht45_read(&v, NULL) == 0x102, "NULL humidity not rejected");
}

static void test_init_probe(void) {
  i2c_script_reset();
  i2c_script_probe(0);
  CHECK(sht45_init() == 0, "probe-ok init failed");
  i2c_script_reset();
  i2c_script_probe(-1);
  CHECK(sht45_init() != 0, "probe-fail init swallowed");
}

static void test_recovery_after_failure(void) {
  /* A failed sample followed by a valid one publishes the valid sample:
   * this is the recovery contract the sensor task relies on. */
  float t = -999.0f, h = -999.0f;
  uint8_t bad[6];
  memcpy(bad, kNominal, 6);
  bad[2] ^= 0xFF;
  prime_measure_ok(bad);
  CHECK(sht45_read(&t, &h) == 0x109, "first (bad) sample not rejected");
  t = h = -999.0f;
  prime_measure_ok(kNominal);
  CHECK(sht45_read(&t, &h) == 0, "recovery sample failed");
  CHECK_CLOSE(t, 25.0f);
  CHECK_CLOSE(h, 50.0f);
}

static void test_conversion_wait_guaranteed(void) {
  /* Regression for the flashed 1-tick defect: at CONFIG_FREERTOS_HZ=100 one
   * tick is a 10 ms quantum and vTaskDelay(1) elapses 0-10 ms by tick phase,
   * which does not guarantee the SHT4x high-repeatability conversion
   * (datasheet tMEAS,h max 8.3 ms). The driver must delay >=2 ticks so
   * worst-case elapsed time covers 8.3 ms. The stub records the delay
   * argument with the truncating device pdMS_TO_TICKS formula. */
  float t = 0.0f, h = 0.0f;
  prime_measure_ok(kNominal);
  host_stub_last_delay_ticks = 0;
  CHECK(sht45_read(&t, &h) == 0, "valid sample with fixed wait failed");
  /* Worst case at 100 Hz: (ticks-1) full quanta after the partial tick. */
  int64_t worst_us =
      ((int64_t)host_stub_last_delay_ticks - 1) * (1000000 / 100);
  CHECK(host_stub_last_delay_ticks >= 2,
        "conversion wait is 1 tick (0-10 ms), not guaranteed, got %u",
        host_stub_last_delay_ticks);
  CHECK(worst_us >= 8300, "worst-case wait %lld us below tMEAS,h max 8.3 ms",
        (long long)worst_us);
}

/* WF15b tick-mapping trap: the device SMP pdMS_TO_TICKS truncates, so the
 * 15 ms "fix" was still 1 tick on target while the old ceiling-division
 * stub computed 2. Pin the mapping so no future edit can reintroduce a
 * sub-2-tick conversion wait. */
static void test_tick_mapping_matches_device(void) {
  CHECK(pdMS_TO_TICKS(10) == 1, "10 ms must be 1 tick, got %u",
        pdMS_TO_TICKS(10));
  CHECK(pdMS_TO_TICKS(15) == 1, "15 ms must be 1 tick (truncating), got %u",
        pdMS_TO_TICKS(15));
  CHECK(pdMS_TO_TICKS(19) == 1, "19 ms must be 1 tick (truncating), got %u",
        pdMS_TO_TICKS(19));
  CHECK(pdMS_TO_TICKS(20) == 2, "20 ms must be 2 ticks, got %u",
        pdMS_TO_TICKS(20));
}

int main(void) {
  test_valid_nominal();
  test_temp_crc_rejected();
  test_humidity_crc_rejected();
  test_both_crc_rejected_independently();
  test_transport_failure_command_phase();
  test_transport_failure_read_phase();
  test_humidity_clamps();
  test_null_args_rejected();
  test_init_probe();
  test_recovery_after_failure();
  test_conversion_wait_guaranteed();
  test_tick_mapping_matches_device();
  if (failures == 0) {
    printf("sht45 host tests: ALL PASS\n");
    return 0;
  }
  printf("sht45 host tests: %d FAILURES\n", failures);
  return 1;
}

/* ================= scriptable I2C stub backend ================= */
#include <stdlib.h>

#include "app_i2c.h"
#include "driver/i2c_master.h"

typedef enum { OP_PROBE, OP_TRANSMIT, OP_RECEIVE } op_t;

#define MAX_STEPS 8
static struct {
  op_t op;
  int retcode;
  uint8_t readback[8];
  int nread;
} g_steps[MAX_STEPS];
static int g_nsteps;
static int g_step_idx;
uint8_t g_tx_bytes[16];
int g_tx_len;
int g_last_rx_len;

void i2c_script_reset(void) {
  g_nsteps = 0;
  g_step_idx = 0;
  g_tx_len = 0;
  g_last_rx_len = 0;
}

static void script_push(op_t op, int retcode, const uint8_t *read_bytes,
                        int nread) {
  if (g_nsteps >= MAX_STEPS) {
    fprintf(stderr, "script overflow\n");
    exit(2);
  }
  g_steps[g_nsteps].op = op;
  g_steps[g_nsteps].retcode = retcode;
  g_steps[g_nsteps].nread = nread > 8 ? 8 : nread;
  if (read_bytes && nread > 0) {
    memcpy(g_steps[g_nsteps].readback, read_bytes, g_steps[g_nsteps].nread);
  } else {
    memset(g_steps[g_nsteps].readback, 0, sizeof(g_steps[g_nsteps].readback));
  }
  g_nsteps++;
}

void i2c_script_probe(int retcode) { script_push(OP_PROBE, retcode, NULL, 0); }
void i2c_script_transmit(int retcode) {
  script_push(OP_TRANSMIT, retcode, NULL, 0);
}
void i2c_script_receive(int retcode, const uint8_t *read_bytes, int nread) {
  script_push(OP_RECEIVE, retcode, read_bytes, nread);
}

static int take_step(op_t want) {
  if (g_step_idx >= g_nsteps || g_steps[g_step_idx].op != want) {
    fprintf(stderr, "script underflow/wrong op (want %d idx %d/%d)\n", want,
            g_step_idx, g_nsteps);
    exit(3);
  }
  return g_step_idx++;
}

/* --- stub implementations of the new I2C master API used by sht45.c --- */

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
  (void)dev_config;
  *ret_handle = (void *)0x2;
  return ESP_OK;
}

int i2c_master_transmit(i2c_master_dev_handle_t i2c_dev,
                        const uint8_t *write_buffer, size_t write_size,
                        int xfer_timeout_ms) {
  (void)i2c_dev;
  (void)xfer_timeout_ms;
  int i = take_step(OP_TRANSMIT);
  if (g_steps[i].retcode == 0) {
    g_tx_len = write_size > 16 ? 16 : (int)write_size;
    memcpy(g_tx_bytes, write_buffer, (size_t)g_tx_len);
  }
  return g_steps[i].retcode;
}

int i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t *read_buffer,
                       size_t read_size, int xfer_timeout_ms) {
  (void)i2c_dev;
  (void)xfer_timeout_ms;
  int i = take_step(OP_RECEIVE);
  if (g_steps[i].retcode == 0) {
    int n = read_size > 8 ? 8 : (int)read_size;
    for (int k = 0; k < n; k++) {
      read_buffer[k] = (k < g_steps[i].nread) ? g_steps[i].readback[k] : 0x00;
    }
    g_last_rx_len = (int)read_size;
  }
  return g_steps[i].retcode;
}

int i2c_master_probe(i2c_master_bus_handle_t bus_handle, uint16_t address,
                     int xfer_timeout_ms) {
  (void)bus_handle;
  (void)address;
  (void)xfer_timeout_ms;
  int i = take_step(OP_PROBE);
  return g_steps[i].retcode;
}
