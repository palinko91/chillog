#pragma once
#define IRAM_ATTR __attribute__((section(".resource_test_iram")))
#define DRAM_ATTR __attribute__((section(".resource_test_dram")))
#define RTC_NOINIT_ATTR __attribute__((section(".resource_test_rtc")))
