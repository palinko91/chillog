/*
 * SPDX-FileCopyrightText: 2015-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "private_include/diskio_sdmmc_private.h"
#include "ffconf.h"
#include "ff.h"
#include "sdmmc_cmd.h"
#include "esp_log.h"
#include "esp_compiler.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static sdmmc_card_t* s_cards[FF_VOLUMES] = { NULL };
static bool s_disk_status_check_en[FF_VOLUMES] = { };

/* WF25 aggregate format observation, corrected WF25b/c (see diskio_sdmmc.h).
 * Single writer: the format worker (begin → exactly one f_mkfs → end) plus
 * the confirm-time reset while the worker is idle. Observer state and
 * coherent snapshot copies are protected by the short s_fmt_mux portMUX
 * critical section: bounded, no retry loop, no blocking task mutex. The
 * lock is never held across SD I/O, erase, logging, UI calls or filesystem
 * operations — timestamps are taken and VBR bytes are parsed outside it;
 * only the small resulting state is published inside. Timestamps are µs
 * (durations only). IO behavior is untouched: counting and the read-only
 * VBR parse observe completed calls and buffer bytes; erase/discard calls,
 * arguments, order and error paths are unchanged. */
static portMUX_TYPE s_fmt_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_fmt_enabled;
static volatile uint32_t s_fmt_job;
static volatile uint8_t s_fmt_pdrv;
static volatile uint8_t s_fmt_erase;
static volatile uint32_t s_fmt_writes;
static volatile uint32_t s_fmt_wcalls;
static volatile uint32_t s_fmt_planned;
static volatile uint32_t s_fmt_trim_start;
static volatile uint32_t s_fmt_trim_count;
static volatile uint32_t s_fmt_trim_ms;
static volatile int64_t s_fmt_plan_us;

/* BPB offsets below mirror the pinned ff.c layout defines (BPB_BytsPerSec
 * 11, BPB_SecPerClus 13, BPB_RsvdSecCnt 14, BPB_NumFATs 16, BPB_RootEntCnt
 * 17, BPB_Media 21, BPB_FATSz16 22, BPB_FATSz32 36, BS_FilSysType 54,
 * BS_FilSysType32 82, BS_55AA 510). */
static uint16_t fmt_rd16(const BYTE *b, int o) { return (uint16_t)(b[o] | ((uint16_t)b[o + 1] << 8)); }
static uint32_t fmt_rd32(const BYTE *b, int o) {
    return (uint32_t)b[o] | ((uint32_t)b[o + 1] << 8) |
           ((uint32_t)b[o + 2] << 16) | ((uint32_t)b[o + 3] << 24);
}
static bool fmt_spc_ok(uint8_t spc) {
    return spc == 1 || spc == 2 || spc == 4 || spc == 8 ||
           spc == 16 || spc == 32 || spc == 64 || spc == 128;
}

/* Read the construction plan from a freshly written sector. Pure function
 * of the buffer bytes: accepts ONLY a fully validating FAT VBR and returns
 * its planned total, else 0. Callers run this OUTSIDE the observer lock
 * (buffer scan + timestamp) and publish only the small result inside it.
 * FAT data, FSINFO, MBR and directory sectors cannot pass: their bytes at
 * the BPB offsets are zeros or boot code, never a consistent geometry plus
 * signature string. exFAT VBRs never validate here, so exFAT planning stays
 * honestly unknown. Planned total = the sectors f_mkfs's own loops write
 * (both FATs of the BPB's FAT size + the root-directory sectors) plus the
 * fixed handful of layout sectors around them (MBR + VBR + backup VBR +
 * 2x FSINFO = 5); verified against the real formatter in tests/host/format. */
static uint32_t fmt_parse_plan(const BYTE *buff) {
    if (buff[510] != 0x55 || buff[511] != 0xAA) return 0;
    if (fmt_rd16(buff, 11) != 512) return 0;
    uint8_t spc = buff[13];
    if (!fmt_spc_ok(spc)) return 0;
    if (fmt_rd16(buff, 14) < 1) return 0;
    uint8_t fats = buff[16];
    if (fats < 1 || fats > 2) return 0;
    uint8_t media = buff[21];
    if (media != 0xF0 && media != 0xF8) return 0;
    uint32_t fatsz, root;
    bool is32 = (buff[82] == 'F' && buff[83] == 'A' && buff[84] == 'T' &&
                 buff[85] == '3' && buff[86] == '2');
    if (is32) {
        if (!(buff[87] == ' ' && buff[88] == ' ' && buff[89] == ' ')) return 0;
        fatsz = fmt_rd32(buff, 36);
        root = spc;
    } else {
        if (!(buff[54] == 'F' && buff[55] == 'A' && buff[56] == 'T')) return 0;
        fatsz = fmt_rd16(buff, 22);
        uint32_t entries = fmt_rd16(buff, 17);
        if (entries == 0) return 0;
        root = (entries * 32u + 511u) / 512u;
    }
    if (fatsz == 0 || fatsz >= 0x100000 || root == 0) return 0;
    return 5u + (uint32_t)fats * fatsz + root;
}

void ff_sdmmc_format_begin(uint32_t job, uint8_t pdrv) {
    portENTER_CRITICAL(&s_fmt_mux);
    s_fmt_job = job;
    s_fmt_pdrv = pdrv;
    s_fmt_erase = FF_SDMMC_ERASE_NONE;
    s_fmt_writes = 0;
    s_fmt_wcalls = 0;
    s_fmt_planned = 0;
    s_fmt_trim_start = 0;
    s_fmt_trim_count = 0;
    s_fmt_trim_ms = 0;
    s_fmt_plan_us = 0;
    portEXIT_CRITICAL(&s_fmt_mux);
    s_fmt_enabled = true;
}

void ff_sdmmc_format_end(void) {
    portENTER_CRITICAL(&s_fmt_mux);
    s_fmt_enabled = false;
    portEXIT_CRITICAL(&s_fmt_mux);
}

void ff_sdmmc_format_reset(void) {
    s_fmt_enabled = false;
    portENTER_CRITICAL(&s_fmt_mux);
    s_fmt_job = 0;
    s_fmt_pdrv = 0;
    s_fmt_erase = FF_SDMMC_ERASE_NONE;
    s_fmt_writes = 0;
    s_fmt_wcalls = 0;
    s_fmt_planned = 0;
    s_fmt_trim_start = 0;
    s_fmt_trim_count = 0;
    s_fmt_trim_ms = 0;
    s_fmt_plan_us = 0;
    portEXIT_CRITICAL(&s_fmt_mux);
}

void ff_sdmmc_format_stats(ff_sdmmc_format_stats_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_fmt_mux);
    out->job = s_fmt_job;
    out->pdrv = s_fmt_pdrv;
    out->erase_state = s_fmt_erase;
    out->write_sectors = s_fmt_writes;
    out->write_calls = s_fmt_wcalls;
    out->planned_sectors = s_fmt_planned;
    out->trim_start = s_fmt_trim_start;
    out->trim_count = s_fmt_trim_count;
    out->trim_ms = s_fmt_trim_ms;
    out->plan_us = s_fmt_plan_us;
    portEXIT_CRITICAL(&s_fmt_mux);
}

static const char* TAG = "diskio_sdmmc";

//Check if SD/MMC card is present
static DSTATUS ff_sdmmc_card_available(BYTE pdrv)
{
    sdmmc_card_t* card = s_cards[pdrv];
    assert(card);
    esp_err_t err = sdmmc_get_status(card);
    if (unlikely(err != ESP_OK)) {
        ESP_LOGE(TAG, "Check status failed (0x%x)", err);
        return STA_NOINIT;
    }
    return 0;
}

/**
*   ff_sdmmc_status() and ff_sdmmc_initialize() return STA_NOINIT when sdmmc_get_status()
*   fails. This error value is checked throughout the FATFS code.
*   Both functions return 0 on success.
*/
static DSTATUS ff_sdmmc_initialize (BYTE pdrv)
{
    return ff_sdmmc_card_available(pdrv);
}

static DSTATUS ff_sdmmc_status(BYTE pdrv)
{
    if (s_disk_status_check_en[pdrv]) {
        return ff_sdmmc_card_available(pdrv);
    }
    return 0;
}

static DRESULT ff_sdmmc_read (BYTE pdrv, BYTE* buff, DWORD sector, UINT count)
{
    sdmmc_card_t* card = s_cards[pdrv];
    assert(card);
    esp_err_t err = sdmmc_read_sectors(card, buff, sector, count);
    if (unlikely(err != ESP_OK)) {
        ESP_LOGE(TAG, "sdmmc_read_blocks failed (0x%x)", err);
        return RES_ERROR;
    }
    return RES_OK;
}

static DRESULT ff_sdmmc_write (BYTE pdrv, const BYTE* buff, DWORD sector, UINT count)
{
    sdmmc_card_t* card = s_cards[pdrv];
    assert(card);
    esp_err_t err = sdmmc_write_sectors(card, buff, sector, count);
    if (unlikely(err != ESP_OK)) {
        ESP_LOGE(TAG, "sdmmc_write_blocks failed (0x%x)", err);
        return RES_ERROR;
    }
    if (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv) {
        /* Parse + timestamp OUTSIDE the observer lock; only the small
         * resulting state is published inside it. The single-writer
         * invariant makes this pre-check safe; the gate is re-verified
         * under the lock before anything is published. */
        uint32_t plan = 0;
        int64_t plan_us = 0;
        if (s_fmt_planned == 0) {
            plan = fmt_parse_plan(buff);
            if (plan != 0) {
                plan_us = esp_timer_get_time();
            }
        }
        portENTER_CRITICAL(&s_fmt_mux);
        if (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv) {
            s_fmt_writes += (uint32_t)count;
            s_fmt_wcalls++;
            if (s_fmt_planned == 0 && plan != 0) {
                s_fmt_planned = plan;
                s_fmt_plan_us = plan_us;
            }
        }
        portEXIT_CRITICAL(&s_fmt_mux);
    }
    return RES_OK;
}

#if FF_USE_TRIM
static DRESULT ff_sdmmc_trim (BYTE pdrv, DWORD start_sector, DWORD sector_count)
{
    sdmmc_card_t* card = s_cards[pdrv];
    assert(card);
    sdmmc_erase_arg_t arg;

    arg = sdmmc_can_discard(card) == ESP_OK ? SDMMC_DISCARD_ARG : SDMMC_ERASE_ARG;
    /* Explicit erase entry/exit observations (recorded, never altering the
     * call below). A declined discard (ioctl RES_PARERR, no call here) or
     * a failed erase both stay visible as truthful non-OK states. The entry
     * timestamp is taken OUTSIDE the lock; the blocking erase call below
     * never runs under it. */
    bool watched = (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv);
    uint32_t enter_ms = 0;
    if (watched) {
        enter_ms = (uint32_t)(esp_timer_get_time() / 1000);
        portENTER_CRITICAL(&s_fmt_mux);
        if (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv) {
            s_fmt_trim_start = (uint32_t)start_sector;
            s_fmt_trim_count = (uint32_t)sector_count;
            s_fmt_erase = FF_SDMMC_ERASE_ACTIVE;
        } else {
            watched = false;
        }
        portEXIT_CRITICAL(&s_fmt_mux);
    }
    esp_err_t err = sdmmc_erase_sectors(card, start_sector, sector_count, arg);
    if (unlikely(err != ESP_OK)) {
        ESP_LOGE(TAG, "sdmmc_erase_sectors failed (%d)", err);
        if (watched) {
            uint32_t dur = (uint32_t)(esp_timer_get_time() / 1000) - enter_ms;
            portENTER_CRITICAL(&s_fmt_mux);
            if (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv) {
                s_fmt_erase = FF_SDMMC_ERASE_DONE_FAIL;
                s_fmt_trim_ms = dur;
            }
            portEXIT_CRITICAL(&s_fmt_mux);
        }
        return RES_ERROR;
    }
    if (watched) {
        uint32_t dur = (uint32_t)(esp_timer_get_time() / 1000) - enter_ms;
        portENTER_CRITICAL(&s_fmt_mux);
        if (s_fmt_enabled && (uint8_t)pdrv == s_fmt_pdrv) {
            s_fmt_erase = FF_SDMMC_ERASE_DONE_OK;
            s_fmt_trim_ms = dur;
        }
        portEXIT_CRITICAL(&s_fmt_mux);
    }
    return RES_OK;
}
#endif //FF_USE_TRIM

static DRESULT ff_sdmmc_ioctl (BYTE pdrv, BYTE cmd, void* buff)
{
    sdmmc_card_t* card = s_cards[pdrv];
    assert(card);
    switch(cmd) {
        case CTRL_SYNC:
            return RES_OK;
        case GET_SECTOR_COUNT:
            *((DWORD*) buff) = card->csd.capacity;
            return RES_OK;
        case GET_SECTOR_SIZE:
            *((WORD*) buff) = card->csd.sector_size;
            return RES_OK;
        case GET_BLOCK_SIZE:
            return RES_ERROR;
#if FF_USE_TRIM
        case CTRL_TRIM:
            if (sdmmc_can_trim(card) != ESP_OK) {
                return RES_PARERR;
            }
            return ff_sdmmc_trim (pdrv, *((DWORD*)buff), //start_sector
                    (*((DWORD*)buff + 1) - *((DWORD*)buff) + 1)); //sector_count
#endif //FF_USE_TRIM
    }
    return RES_ERROR;
}

void ff_sdmmc_set_disk_status_check(BYTE pdrv, bool enable)
{
    s_disk_status_check_en[pdrv] = enable;
}

void ff_diskio_register_sdmmc(BYTE pdrv, sdmmc_card_t* card)
{
    static const ff_diskio_impl_t sdmmc_impl = {
        .init = &ff_sdmmc_initialize,
        .status = &ff_sdmmc_status,
        .read = &ff_sdmmc_read,
        .write = &ff_sdmmc_write,
        .ioctl = &ff_sdmmc_ioctl
    };
    s_cards[pdrv] = card;
    s_disk_status_check_en[pdrv] = false;
    ff_diskio_register(pdrv, &sdmmc_impl);
}

BYTE ff_diskio_get_pdrv_card(const sdmmc_card_t* card)
{
    for (int i = 0; i < FF_VOLUMES; i++) {
        if (card == s_cards[i]) {
            return i;
        }
    }
    return 0xff;
}

BYTE ff_diskio_get_pdrv_cnt_card(const sdmmc_card_t* card)
{
    BYTE num = 0;
    for (int i = 0; i < FF_VOLUMES; i++) {
        if (card == s_cards[i]) {
            num += 1;
        }
    }
    return num;
}
