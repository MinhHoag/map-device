#pragma once
#include <cstdint>
constexpr int ESP_PARTITION_TYPE_DATA = 1, ESP_PARTITION_SUBTYPE_ANY = 0;
struct esp_partition_t { uint32_t address, size; };
inline const esp_partition_t *esp_partition_find_first(int, int, const char *) {
    static esp_partition_t model = {0x190000, 0x600000};
    return &model;
}
