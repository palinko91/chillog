#pragma once

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Shared I2C0 bus: GT911 touch, SHT45 sensor, PCF8563 RTC.
// SCL20/SDA19 with internal pull-ups (same wiring and pull-up behavior as the
// legacy-driver setup this replaces). Created once by app_i2c_init(); every
// user adds its own device handle to the returned bus. Call before any
// touch/sensor/RTC use.
#define APP_I2C_PORT I2C_NUM_0
#define APP_I2C_SCL_GPIO GPIO_NUM_20
#define APP_I2C_SDA_GPIO GPIO_NUM_19
#define APP_I2C_CLK_HZ 400000

esp_err_t app_i2c_init(void);
i2c_master_bus_handle_t app_i2c_bus(void);

#ifdef __cplusplus
}
#endif
