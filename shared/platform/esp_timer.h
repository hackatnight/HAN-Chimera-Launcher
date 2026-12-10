/* Builds outside ESP-IDF: the launcher's microsecond clock. */
#pragma once
#include <stdint.h>
#include "papp/papp.h"
static inline int64_t esp_timer_get_time(void) { return papp_time_us(); }
