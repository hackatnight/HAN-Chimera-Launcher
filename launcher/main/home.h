#pragma once
#include <stdbool.h>

#include "esp_err.h"

/* Builds the launcher home screen and starts its task (after display, input,
 * audio and the App Manager are up). */
esp_err_t home_start(void);
/* Safe boot (a board button held at power-on): defaults instead of saved settings, no last-app. */
extern bool g_safe_boot;
