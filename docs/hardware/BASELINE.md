# Chillog hardware/software baseline

Observed in source at 84517c8fe8badaa43b3edf79c9e6aa8f4fecd824.
Physical hardware identity and current wiring still require confirmation.

| Area | Baseline |
| --- | --- |
| MCU | ESP32-S3, 16 MB flash; PSRAM configured |
| Display | 480x272 TFT, RGB565, RGB panel, backlight GPIO2 |
| Touch | GT911 on I2C0, SCL20 and SDA19 |
| Sensor firmware | SHT45, address0x44; user confirms the fitted sensor is SHT45 (board photo also shows an SHT3x marking — treated as a photo of other stock, not the fitted unit; no device measurement made here) |
| Clock firmware | PCF8563, address0x51 |
| Planned gauge | MAX17048 at0x36, not implemented in reviewed firmware |
| Storage | SPIFFS partition: offset0x2F0000, size0x200000 (2 MiB) |
| App | Factory partition, offset0x10000, size0x2E0000; no OTA slots |
| UI | EEZ Studio source plus LVGL9.4 generated C and custom C/C++ glue |

See pinmap.json before reusing a pin. GPIO8 and9 are physically assigned to
LCD data in this design. Share the existing I2C bus for a proposed gauge; check
pull-ups, addresses, bus capacitance and power-off behavior first.
GPIO19/20 are also native USB-capable pins, so do not assume that enabling
native USB is independent of the current I2C board routing.

Files:
- main/main.c: GPIOs, display/touch init, SPIFFS mount, UI ticks, Wi-Fi monitor.
- main/sht45.c and pcf8563.c: sensor and clock transactions.
- main/ui/actions.cpp: sensor task and CSV session lifecycle.
- main/chart_manager.c, app_flow_glue.cpp: chart/history/storage glue.
- main/ui/vars.c: custom UI state, including a battery-percentage variable
  (producer: main/max17048.c optional-gauge monitor; TFT shows "n/a" while
  no valid poll exists — see POWER_REVIEW.md, wiring not approved).
- main/max17048.c: optional read-only MAX17048 monitor (shared I2C0 bus,
  explicit validity snapshot; never fabricates 0 %).
- main/app_wifi.c and web_server.c: AP/STA and browser endpoints.
- spiffs/web: dashboard, Chart.js, Wi-Fi setup page.
- main/CMakeLists.txt: SPIFFS image is generated at every build but is NOT part
  of the default flash target (`FLASH_IN_PROJECT` removed 2026-10-25; explicit
  provisioning via `storage-flash`). See CURRENT_STATE.md.

Protect logs when flashing or changing mount policy. The current mount sets
format_if_mount_failed=true; app-flash alone cannot protect files from a later
runtime format. The firmware has no proven upgrade/data-preservation gate yet.

Correction 2026-10-25 (f5e3df0; historical baseline above preserved): ordinary
project flashing now omits the SPIFFS image by construction, `storage.bin` is
still generated, and the standalone `storage-flash` op is the only provisioning
path. The runner still defaults to application-only flashing and all execution
and acknowledgment controls are unchanged. Bootloader/partition changes still
require separate review.
