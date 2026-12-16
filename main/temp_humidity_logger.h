#ifndef TEMP_HUMIDITY_LOGGER_H
#define TEMP_HUMIDITY_LOGGER_H

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_LOG_FILES 100
#define MAX_FILENAME_LENGTH 64
#define MAX_LOG_ENTRIES_PER_FILE 1000
#define LOG_PATH "/storage/logs"

typedef struct {
    float temp_upper;
    float temp_lower;
    float humid_upper;
    float humid_lower;
    bool temp_enabled;
    bool humid_enabled;
} log_thresholds_t;

typedef struct {
    char filename[MAX_FILENAME_LENGTH];
    char date[32];  // YYYY-MM-DD format
    bool has_thresholds;
    log_thresholds_t thresholds;
} log_file_info_t;

typedef struct {
    time_t timestamp;
    float temperature;
    float humidity;
    char temp_alert[32];
    char humid_alert[32];
} log_entry_t;

esp_err_t logger_init(void);
esp_err_t logger_start_new_session(const log_thresholds_t *thresholds);
esp_err_t logger_stop_session(void);
esp_err_t logger_add_entry(float temperature, float humidity);
esp_err_t logger_get_log_files(log_file_info_t **files, int *count);
esp_err_t logger_read_log_file(const char *filename, log_entry_t **entries, int *count);
esp_err_t logger_delete_log_file(const char *filename);
esp_err_t logger_delete_all_logs(void);
bool logger_is_logging(void);
esp_err_t logger_get_current_thresholds(log_thresholds_t *thresholds);

#ifdef __cplusplus
}
#endif

#endif // TEMP_HUMIDITY_LOGGER_H