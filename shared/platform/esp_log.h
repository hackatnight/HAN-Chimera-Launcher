/* Builds outside ESP-IDF: ESP_LOGE/W go to the app log, ESP_LOGI/D/V are dropped (hot paths log in some cores). */
#pragma once
#include "papp/papp.h"
#define ESP_LOGE(tag, fmt, ...) papp_log("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGW(tag, fmt, ...) papp_log("%s: " fmt "\n", tag, ##__VA_ARGS__)
#define ESP_LOGI(tag, fmt, ...) do { } while (0)
#define ESP_LOGD(tag, fmt, ...) do { } while (0)
#define ESP_LOGV(tag, fmt, ...) do { } while (0)
