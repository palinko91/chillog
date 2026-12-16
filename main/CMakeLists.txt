# SET(SOURCES screens/ui_Screen1.c
#     ui.c
#     ui_helpers.c)

# add_library(ui ${SOURCES})

file(GLOB_RECURSE SOURCES_C *.c)
file(GLOB_RECURSE SOURCES_CPP *.cpp)

# Explicit membership also makes this CMake edit trigger source discovery.
# CONFIGURE_DEPENDS is not valid in IDF's script-mode component pass.
list(APPEND SOURCES_C "${CMAKE_CURRENT_LIST_DIR}/app_resources.c")
list(REMOVE_DUPLICATES SOURCES_C)

idf_component_register(
    SRCS ${SOURCES_C} ${SOURCES_CPP}
    INCLUDE_DIRS "." "ui"
    REQUIRES lvgl esp_lcd esp_lvgl_port esp_lcd_touch_gt911 spiffs esp_timer esp_driver_ledc esp_driver_gpio esp_driver_i2c esp_wifi esp_http_server nvs_flash mdns esp_system heap fatfs esp_driver_sdspi esp_driver_spi
    # WF06 Precision website served from the application image: after an
    # app-only flash the device serves these bytes (never stale SPIFFS or
    # browser copies). Explicit file list only — CONFIGURE_DEPENDS is
    # invalid in ESP-IDF 6.1 script-mode includes.
    EMBED_FILES "web/index.html" "web/settings.html" "web/clock.html"
                "web/app.css" "web/app.js" "web/chart.js"
    )

# The global S32C1I/PSRAM workaround may route atomics through emulation.
# Our failure-hook operands are explicitly DRAM, so use the same hardware
# atomic compiler switch as IDF's stdatomic_s32c1i.c, only for this source.
# Guard source properties from IDF's early script-mode component discovery.
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND CONFIG_IDF_TARGET_ESP32S3)
    set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/app_resources.c"
        PROPERTIES COMPILE_OPTIONS "-mno-disable-hardware-atomics")
endif()

    
# Ordinary `idf.py flash` must never overwrite recorded sessions: the storage
# image is generated at every build but is NOT part of the default flash
# target. Explicit provisioning remains available via `idf.py storage-flash`.
spiffs_create_partition_image(storage ../spiffs)

