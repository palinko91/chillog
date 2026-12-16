/* Host-test stub of the new ESP-IDF I2C master driver API subset used by
 * main/max17048.c (driver/i2c_master.h, ESP-IDF 5.2+/6.x). Behaviour is
 * script-driven by tests/host/max17048/test_max17048.c; declarations live
 * here, definitions live there. Only the fields and calls the production code
 * uses are modelled (probe + transmit_receive; plain transmit is stubbed to
 * fail the test if ever called, proving the diagnostic never writes). */
#ifndef HOST_STUB_DRIVER_I2C_MASTER_H
#define HOST_STUB_DRIVER_I2C_MASTER_H

#include <stddef.h>
#include <stdint.h>

typedef int i2c_port_num_t;
#define I2C_NUM_0 0

typedef int i2c_clock_source_t;
#define I2C_CLK_SRC_DEFAULT 0

typedef int i2c_addr_bit_len_t;
#define I2C_ADDR_BIT_LEN_7 0

typedef void *i2c_master_bus_handle_t;
typedef void *i2c_master_dev_handle_t;

typedef struct {
  i2c_port_num_t i2c_port;
  int sda_io_num;
  int scl_io_num;
  i2c_clock_source_t clk_source;
  uint8_t glitch_ignore_cnt;
  struct {
    uint32_t enable_internal_pullup : 1;
  } flags;
} i2c_master_bus_config_t;

typedef struct {
  i2c_addr_bit_len_t dev_addr_length;
  uint16_t device_address;
  uint32_t scl_speed_hz;
} i2c_device_config_t;

int i2c_new_master_bus(const i2c_master_bus_config_t *bus_config,
                       i2c_master_bus_handle_t *ret_bus_handle);
int i2c_master_bus_add_device(i2c_master_bus_handle_t bus_handle,
                              const i2c_device_config_t *dev_config,
                              i2c_master_dev_handle_t *ret_handle);
int i2c_master_transmit(i2c_master_dev_handle_t i2c_dev,
                        const uint8_t *write_buffer, size_t write_size,
                        int xfer_timeout_ms);
int i2c_master_receive(i2c_master_dev_handle_t i2c_dev, uint8_t *read_buffer,
                       size_t read_size, int xfer_timeout_ms);
int i2c_master_transmit_receive(i2c_master_dev_handle_t i2c_dev,
                                const uint8_t *write_buffer, size_t write_size,
                                uint8_t *read_buffer, size_t read_size,
                                int xfer_timeout_ms);
int i2c_master_probe(i2c_master_bus_handle_t bus_handle, uint16_t address,
                     int xfer_timeout_ms);

#endif
