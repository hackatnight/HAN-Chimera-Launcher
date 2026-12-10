/* Builds outside ESP-IDF (P4 .papp apps): the cores' placement tags become the launcher's.
 * IRAM_ATTR = hot code in the P4's internal SRAM, DRAM_ATTR = hot data there (papp.h PAPP_FAST*). */
#pragma once
#include "papp/papp.h"
#ifdef ESP_ATTR_NO_FAST     /* A/B builds: everything tagged stays in PSRAM */
#define IRAM_ATTR
#define DRAM_ATTR
#else
#define IRAM_ATTR        __attribute__((section(".fast.text")))
#define DRAM_ATTR        PAPP_FAST_DATA
#endif
#define EXT_RAM_ATTR
#define EXT_RAM_BSS_ATTR
#define WORD_ALIGNED_ATTR __attribute__((aligned(4)))
