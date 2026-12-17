#pragma once

#include <stdbool.h>
#include "aquarium.h"
#include "esp_err.h"

enum {
    DISPLAY_BOOT_GPIO = 9,
    DISPLAY_OFFSET_MIN = -60,
    DISPLAY_OFFSET_MAX = 60,
    DISPLAY_OFFSET_DEFAULT = 26,
};

esp_err_t display_init(void);
esp_err_t display_present(const aquarium_row_t *pixels, bool flip_x, bool flip_y, int offset);
esp_err_t display_set_backlight(uint8_t percent);
