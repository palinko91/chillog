# Chillog

Chillog is an ESP32-S3 temperature and humidity logger with a touchscreen and a local web interface. It reads an SHT45 sensor, records CSV sessions to internal flash or a microSD card, and lets you view live measurements and browse saved recordings on the device or in a browser.

The USB-powered logger is working and tested. Enclosure models, a wiring diagram image, and a parts list are included under [`assets/`](assets/). Portable battery power remains a planned stage, not a validated build.

## What it does

- Live temperature and humidity charts on the touchscreen and website.
- Browse saved sessions while a new recording continues; return to LIVE to catch up.
- Temperature display in °C or °F, with humidity in %RH. CSV temperature data stays in °C.
- Configurable recording interval and temperature/humidity limits. Limits are locked during recording; changes made after Stop apply to the next session.
- CSV download, browser chart zoom/pan, image export, and light/dark themes.
- Internal SPIFFS storage plus optional FAT32 or exFAT microSD storage, with storage status, capacity, and an explicit SD-format action.
- Wi-Fi access-point and station modes. Saved Wi-Fi credentials allow a brief automatic time-sync attempt at boot; the radio then turns off until enabled by the user.
- Invalid sensor readings remain missing data rather than becoming false zero readings.

## Parts

### USB-powered build

| Part | What to use |
| --- | --- |
| ESP32-S3 touchscreen board | A compatible VIEWE RGB-display board with GT911 touch, 16 MB flash, and 8 MB PSRAM. The checked-in firmware uses **480 × 272**, RGB565. Match the board revision, resolution, and pinout before buying or flashing. |
| Temperature/humidity sensor | **Sensirion SHT45 I²C breakout**, compatible with 3.3 V power and logic; address `0x44`. An SHT3x module is not a drop-in replacement for this driver. |
| USB cable and supply | A data-capable cable for the board's USB-to-UART programming port and a suitable regulated 5 V USB supply. |
| Connections | Suitable sensor cable/connectors and a common ground. The current firmware connections are listed below. |
| microSD card — optional | A **32 GB FAT32 card** is the tested configuration. Internal flash can be used without a card. A card reader is useful for backups and bulk file transfers. |

See the [SHT45 manufacturer page](https://sensirion.com/products/catalog/SHT45) for sensor specifications. This is a board-specific firmware configuration, not a universal binary for every ESP32 display.

### Planned portable-power build

These are the intended additional parts; the battery-powered assembly is **not yet a validated build**.

| Part | Planned specification |
| --- | --- |
| UPS / boost charger | **5 V 1 A Uninterruptible Power Supply (UPS) & Boost Charging Module**, intended for a single-series-cell, nominal 3.7 V Li-ion pack. The exact module, protection, charging settings, and ability to supply the complete display/Wi-Fi load still need verification. |
| Battery | **3 × LG HG2 18650, 3000 mAh cells**, specified with a 20 A discharge rating. The intended arrangement is **1S3P**: three cells in parallel, not three in series. Nominal capacity is about 9000 mAh at cell voltage; that is not a 5 V capacity or runtime guarantee. |
| Pack and mounting | A suitable assembled/protected pack or holder, correctly rated wiring/connectors, insulation, strain relief, and an enclosure. Final choices depend on the completed power design. |
| Battery gauge — optional addition | MAX17048 for a 1S pack. A read-only monitoring driver is included (see below); the gauge hardware is **optional** and its wiring is **not approved** — see the Power review. |

Wiring reference: [`assets/wiring.png`](assets/wiring.png) is the included wiring diagram image, and [`assets/part_list.txt`](assets/part_list.txt) lists user-supplied part links. The parts list is not a battery-wiring schematic. Charger/pack connections, protection, USB power isolation, and switch placement still need verification. Existing open questions are recorded in [Power review](docs/hardware/POWER_REVIEW.md).

### Battery monitoring (optional MAX17048)

The firmware includes a read-only MAX17048 monitor (`main/max17048.c`) on the
existing shared I2C bus (SCL20/SDA19 — never GPIO8/9, which are LCD data).
It polls voltage (VCELL) and state of charge (SOC) every 10 s in its own
task; it never writes gauge registers, calibration, or configuration.

- **TFT:** the top-bar battery icon shows the percentage (existing EEZ
  `battery_percentage` variable) only while readings are valid.
- **Web dashboard / `GET /api/health`:** `battery_valid`, `battery_pct`
  (%), and `battery_v` (V) — nulls while unavailable.
- **No gauge fitted / I2C failure:** the TFT shows `n/a` and the API
  reports nulls. A failed sensor is never displayed as 0 %.

The gauge is optional: a USB-powered unit without it behaves exactly as
before. **This software does not approve any battery wiring.** Retain
VDD-to-Bat for 1S sensing, and note the MAX17048 front/rear GND pads are
common — connecting them across a protection switch can bypass it. Charger,
protection topology, and USB isolation remain unverified
([Power review](docs/hardware/POWER_REVIEW.md)). SOC from the gauge's
default model is an estimate, not a precision measurement or a protection
cutoff.

Troubleshooting `Battery n/a`: the monitor has not completed a valid poll —
check the gauge is powered from the cell (VDD-to-Bat), shares SCL20/SDA19
at 3.3 V logic, and ACKs at `0x36` (see `MAX17048` serial logs at boot).

### External battery-pack print

The battery pack assembly requires an additional 3D-printed component that is **not** included among the STL files in this repository.

- Download and print it separately from the external model page: <https://makerworld.com/models/2162190>
- The full user-supplied shopping list, including this external print, remains in [`assets/part_list.txt`](assets/part_list.txt).

The model page is the source for its printing and assembly notes. Linking to it does not imply MakerWorld endorses this project.

An external RTC module is not required for the intended build.

## Board and connections

| Item | Current configuration |
| --- | --- |
| MCU | ESP32-S3, dual-core Xtensa LX7, up to 240 MHz |
| Memory | 16 MB flash, 8 MB PSRAM |
| Display | 480 × 272 RGB TFT, RGB565 |
| Touch | GT911, sharing the I²C bus with the sensor |
| Wireless | 2.4 GHz Wi-Fi |
| Firmware baseline | ESP-IDF **6.1.0**, LVGL **9.6.0** |

### SHT45 connection reference

| SHT45 breakout | Board connection |
| --- | --- |
| Supply | 3.3 V, using a breakout that supports it |
| GND | GND |
| SDA | **GPIO19** |
| SCL | **GPIO20** |

The sensor and GT911 share the existing I²C bus. GPIO8/9 are used by the LCD; do not reuse them for a sensor. GPIO19/20 also have native-USB functions, so use the board's USB-to-UART programming connection with this pin configuration.

The current SD interface uses SPI2: **MOSI GPIO11, MISO GPIO13, SCLK GPIO12, CS GPIO10**. These are firmware references for the compatible board's card slot; verify the actual board revision before wiring an external socket. See [pinmap.json](docs/hardware/pinmap.json) and [main.c](main/main.c) for the board assignments.

## Enclosure and wiring files

The print-ready enclosure parts are supplied as STL files. The editable FreeCAD source is supplied separately; use it for revisions rather than editing the STL files directly.

| File | Contents |
| --- | --- |
| [`assets/house/Chillog_Housing.stl`](assets/house/Chillog_Housing.stl) | Main enclosure STL |
| [`assets/house/Chillog_BatteryCradle.stl`](assets/house/Chillog_BatteryCradle.stl) | Battery cradle STL |
| [`assets/house/Chillog_BatteryCover.stl`](assets/house/Chillog_BatteryCover.stl) | Battery cover STL |
| [`assets/house/Chillog_SensorCover.stl`](assets/house/Chillog_SensorCover.stl) | Sensor cover STL |
| [`assets/house/Chillog_USB_Bridge.stl`](assets/house/Chillog_USB_Bridge.stl) | USB bridge STL |
| [`assets/house/Chillog.FCStd`](assets/house/Chillog.FCStd) | Editable FreeCAD enclosure source |
| [`assets/wiring.png`](assets/wiring.png) | Wiring diagram image |
| [`assets/part_list.txt`](assets/part_list.txt) | User-supplied parts list with purchase links |

No print settings, tolerances, fasteners, or assembly order are specified here. Check fit against the actual board revision before final assembly.

### Wiring

![Chillog wiring diagram](assets/wiring.png)

The image above is also available as [`assets/wiring.png`](assets/wiring.png). It is an included reference image, not a validated power design. Do not assemble or energize a battery pack from this image alone; see [Power review](docs/hardware/POWER_REVIEW.md).

## Build and install

### 1. Prepare the development environment

Install **ESP-IDF 6.1.0** using Espressif's [ESP32-S3 setup guide](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/get-started/index.html). Use an activated ESP-IDF terminal, or the Espressif VS Code extension configured for that SDK.

Clone the repository:

```sh
git clone --recurse-submodules https://github.com/palinko91/chillog.git
cd chillog
```

Keep the checked-in `sdkconfig`, `sdkconfig.defaults`, `dependencies.lock`, component overrides, and partition table. The project already targets ESP32-S3; do not routinely regenerate these with `set-target` or upgrade dependencies.

Check the environment and build:

```sh
idf.py --version
python scripts/chillog/compatibility.py
idf.py -B build/chillog-agent build
```

The first build may download dependencies declared by the project. The application retains its original build name: **`build/chillog-agent/viewe_7.bin`**. That filename does not mean the current display configuration is 7-inch or 800 × 480.

### 2. First installation on a new board

Use the actual serial port for your board. `/dev/ttyUSB0` below is a Linux example; Windows commonly uses a port such as `COM3`.

```sh
idf.py -B build/chillog-agent -p /dev/ttyUSB0 flash
```

This installs the bootloader, partition table, and application. The default flash target **does not write the SPIFFS storage image**.

For a new, unprovisioned board, install the internal filesystem separately if you want internal recording storage and fallback:

```sh
idf.py -B build/chillog-agent -p /dev/ttyUSB0 storage-flash
```

**`storage-flash` replaces the internal storage partition with the repository's SPIFFS image, including any recordings already there.** Use it only for initial provisioning or a deliberate, backed-up replacement. A usable SD card can operate independently, but unprovisioned internal storage will not provide fallback. Mount failures do not trigger automatic formatting.

### 3. Updating an existing Chillog

Stop any recording first. Build, then flash only the application:

```sh
idf.py -B build/chillog-agent build
idf.py -B build/chillog-agent -p /dev/ttyUSB0 app-flash
```

`app-flash` preserves the partition table, bootloader, NVS credentials, and recording storage. A build still generates `storage.bin`; its existence is not a reason to flash it. Do not use `erase-flash` or `storage-flash` for a routine update.

### 4. Read startup messages

```sh
idf.py -B build/chillog-agent -p /dev/ttyUSB0 monitor --no-reset
```

Exit with **Ctrl+]**. Only one program can own the serial port at a time. `--no-reset` avoids restarting the device just to observe it.

The repository also provides a dry-run-first [SDK runner](scripts/chillog/idf_tool.py), [compatibility check](scripts/chillog/compatibility.py), and [workflow instructions](docs/agent-workflow/WORKFLOW.md) for development.

## First use

1. With power off, insert the SD card if you plan to use it. Power on using USB.
2. Check that temperature and humidity appear. Set the recording interval and any limits while recording is stopped.
3. For dated filenames, obtain a trusted time first. With saved network credentials, boot attempts STA-only synchronization for up to 30 seconds, then turns Wi-Fi off. This requires a reachable network and time server; an early Start can end that attempt.
4. Enable Wi-Fi from the touchscreen when you want the website. Use the displayed station IP, or join the device's **`*Chillog*`** access point and open **http://192.168.4.1/**. **http://chillog.local/** may also work when your network supports mDNS.
5. Open `/clock` on the device's website if internet time is unavailable. Without trusted time, `ID_*` session names are intentional. The current project timezone is **CET/CEST (Budapest)**; other locations need a reviewed timezone configuration change.
6. Press **Start**. You can browse history without adding new points to old sessions; return to LIVE to see the current recording. On the website, zoom/pan pauses following; **Resume live** returns to the newest samples.
7. Press **Stop** to finalize the CSV. Browse it on the touchscreen or download it from the website.

Wi-Fi is normally off after the boot-sync window, so enable it again if the website is unreachable. The logger continues recording without a browser connection.

## Storage behavior

- Healthy SD storage is preferred when a recording starts; otherwise the logger uses available internal storage. A session stays bound to the destination it started on.
- SD CSVs live in **`/chillog/`** on the card. The merged catalog distinguishes them with `sd:` identities on the device and **[SD]** labels on the website.
- Insert or remove the card only while the device is powered off. Hot-swap is not a supported workflow.
- Storage settings show the card state, filesystem, total/used/free capacity, and percentage. Small recordings on a large card can correctly show **0%**.
- **Format SD card erases the entire card filesystem**, including files outside `/chillog/`; it does not erase internal recordings. Back up the card first. After confirming, leave power on and the card inserted until the operation finishes.
- FAT32 and exFAT support are compiled in. FAT32 has been exercised on this device; exFAT has host-level tests but has not been accepted on physical media.

## Project files and verification

| Path | Purpose |
| --- | --- |
| [`main/`](main/) | Firmware, sensor, recording, storage, Wi-Fi, and chart logic |
| [`main/web/`](main/web/) | Browser UI embedded in the application image |
| [`eez_project/`](eez_project/) | EEZ Studio UI source |
| [`components/`](components/) | Display/LVGL components and project-local FatFs override |
| [`tests/host/`](tests/host/) | Host regression suites |
| [`docs/agent-workflow/CURRENT_STATE.md`](docs/agent-workflow/CURRENT_STATE.md) | Detailed implementation and acceptance history |

Host suites and ESP-IDF builds support the implementation, alongside user/device checks of recording, storage, charts, web LIVE, and settings. See the acceptance history for exact revisions and test scope. The optional MAX17048 battery-monitoring software is included; physical battery-pack wiring validation remains pending and not approved, and not every card or board combination has been tested.

The display integration originated from the VIEWE ESP32/LVGL port. Chillog adds the sensor, recording/storage system, native UI, and browser functionality described here.
