#pragma once
#include "Arduino.h"
#define ESP_ARDUINO_VERSION_MAJOR 2
typedef struct {
    uint32_t magic_word;
    uint32_t secure_version;
    uint8_t reserved[28];
    char version[32];
    char project_name[32];
    char time_[16];
    char date_[16];
    char idf_ver[32];
    uint8_t app_elf_sha256[65];
} esp_app_desc_t;
struct esp_partition_t { int dummy; };
inline const esp_partition_t* esp_ota_get_running_partition() { return nullptr; }
inline esp_err_t esp_partition_read(const esp_partition_t*, size_t, void*, size_t) { return 0; }
inline esp_err_t esp_ota_get_partition_description(const esp_partition_t*, esp_app_desc_t*) { return 0; }
