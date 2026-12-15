#pragma once
#include <cstdint>

constexpr uint8_t ESP_IMAGE_HEADER_MAGIC = 0xe9;
constexpr unsigned ESP_IMAGE_MAX_SEGMENTS = 16;

struct esp_image_header_t {
    uint8_t magic;
    uint8_t segment_count;
    uint8_t fields[21];
    uint8_t hash_appended;
};
static_assert(sizeof(esp_image_header_t) == 24);
struct esp_image_segment_header_t {
    uint32_t load_addr;
    uint32_t data_len;
};

struct esp_ota_select_entry_t {
    uint32_t ota_seq;
    uint8_t seq_label[20];
    uint32_t ota_state;
    uint32_t crc;
};
static_assert(sizeof(esp_ota_select_entry_t) == 32);
int bootloader_common_get_active_otadata(esp_ota_select_entry_t *slots);
