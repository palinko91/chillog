/*
 * SPDX-FileCopyrightText: 2017-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "sd_protocol_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Enable/disable SD card status checking
 *
 * @param pdrv   drive number
 * @param enable mock ff_sdmmc_status function (return 0)
 */
void ff_sdmmc_set_disk_status_check(BYTE pdrv, bool enable);

/**
 * Register SD/MMC diskio driver
 *
 * @param pdrv  drive number
 * @param card  pointer to sdmmc_card_t structure describing a card; card should be initialized before calling f_mount.
 */
void ff_diskio_register_sdmmc(unsigned char pdrv, sdmmc_card_t* card);

/**
 * @brief Get the first registered drive number corresponding to a card
 *
 * @param card The card to get its drive number
 * @return Driver number to the card
 */
BYTE ff_diskio_get_pdrv_card(const sdmmc_card_t* card);

/* Erase (discard) observation states. Numeric contract shared with the
 * format owner (see app_format.h chillog_format_erase_t); both sides
 * assert equality at compile time. */
#define FF_SDMMC_ERASE_NONE 0      /* no discard observed this job */
#define FF_SDMMC_ERASE_ACTIVE 1    /* discard entered, not yet exited */
#define FF_SDMMC_ERASE_DONE_OK 2   /* discard exited successfully */
#define FF_SDMMC_ERASE_DONE_FAIL 3 /* discard attempted and failed */

/**
 * @brief Aggregate format-job disk observations (WF25, narrowly scoped;
 * corrected WF25b: job/drive-bound, coherent, planned total).
 *
 * Exactly one explicit format job at a time. begin() binds the observation
 * to a job id + drive, zeroes everything and enables; end() disables while
 * retaining the tagged data for the post-job read; reset() disables and
 * clears (used when a new job is published, before it starts work).
 * Disabled by default: zero effect on normal reads/writes/logging.
 * Writes/trim on any other drive are executed normally but never counted.
 * No logging, no heap allocation, no UI calls. TRIM/discard/erase semantics
 * are untouched (same calls, arguments, order and error paths; outcomes are
 * only recorded, including failure). Readers use the coherent snapshot
 * below (short portMUX critical section; single writer, bounded, no retry
 * loop, no blocking task mutex).
 */
typedef struct {
    uint32_t job;             /* job tag from begin, 0 = no job */
    uint8_t pdrv;             /* drive bound at begin */
    uint8_t erase_state;      /* FF_SDMMC_ERASE_* (explicit entry/exit) */
    uint32_t write_sectors;   /* completed sector writes, this job + drive */
    uint32_t write_calls;     /* completed write calls, this job + drive */
    uint32_t planned_sectors; /* construction total read from the real
                               * formatter's own VBR (0 = unknown: exFAT or
                               * VBR not yet written — stay indeterminate) */
    uint32_t trim_start;      /* discard request start sector (0 if none yet) */
    uint32_t trim_count;      /* discard request sector span (0 if none yet) */
    uint32_t trim_ms;         /* measured discard duration, ms (0 until done) */
    int64_t plan_us;          /* construction-start timestamp: the VBR write
                               * that established the plan (0 if unknown) */
} ff_sdmmc_format_stats_t;
void ff_sdmmc_format_begin(uint32_t job, uint8_t pdrv);
void ff_sdmmc_format_end(void);
void ff_sdmmc_format_reset(void);
void ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *out);

#ifdef __cplusplus
}
#endif
