#pragma once
/* Mechanical lwIP arch/types stub: identical widths, no behavior. */
#include <stdint.h>
#include <stddef.h>
#include <assert.h>
typedef uint8_t u8_t;
typedef int8_t s8_t;
typedef uint16_t u16_t;
typedef int16_t s16_t;
typedef uint32_t u32_t;
typedef int32_t s32_t;
#define LWIP_UNUSED_ARG(x) (void)(x)
#define LWIP_ASSERT(message, assertion) assert(assertion)
