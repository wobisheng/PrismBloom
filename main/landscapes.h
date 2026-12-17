#pragma once

#include "aquarium.h"

enum {
    LANDSCAPE_FIRST = SCENE_AURORA,
    LANDSCAPE_END = SCENE_SPACE + 1,
    LANDSCAPE_COUNT = LANDSCAPE_END - LANDSCAPE_FIRST,
    LANDSCAPE_PROTOCOL = 9,
    SCENERY_PROTOCOL = 10,
    LANDSCAPE_SUNSET_PROTOCOL = 13,
    LANDSCAPE_DAY = 4,
    LANDSCAPE_SUNSET = 8,
    LANDSCAPE_SUNRISE = 12,
    LANDSCAPE_TIME_MASK = 12,
};

typedef struct {
    uint8_t speed, amount, size, glow, interval, detail, style, flags, extra, secondary_speed;
    uint8_t primary[3], secondary[3];
} landscape_settings_t;

extern const landscape_settings_t landscape_defaults[LANDSCAPE_COUNT];
bool landscape_settings_valid(uint8_t scene, const landscape_settings_t *value);
bool landscape_packet_valid(const uint8_t *packet, size_t length);
void landscape_play(const uint8_t *packet);
void landscape_step(uint8_t scene, const landscape_settings_t settings[LANDSCAPE_COUNT]);
void landscape_draw(aquarium_row_t *pixels, uint8_t scene, bool show_clouds, int sky_override);
void landscape_set_sprite(uint8_t scene, const aquarium_sprite_t *sprite);
