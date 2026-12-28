#ifndef _STUB_SYSTEM_H
#define _STUB_SYSTEM_H

#include <stdbool.h>
#include <stdint.h>
#include "config.h"

#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#define LIKELY(x)   __builtin_expect(!!(x), 1)
#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define ARRAYLEN(a) (sizeof(a) / sizeof((a)[0]))

#endif
