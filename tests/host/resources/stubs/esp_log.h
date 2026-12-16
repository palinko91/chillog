#pragma once
void resource_test_log(char level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
#define ESP_LOGI(tag,...) resource_test_log('I',tag,__VA_ARGS__)
#define ESP_LOGW(tag,...) resource_test_log('W',tag,__VA_ARGS__)
#define ESP_LOGE(tag,...) resource_test_log('E',tag,__VA_ARGS__)
