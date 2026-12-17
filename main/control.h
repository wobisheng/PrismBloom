#pragma once

#include "aquarium.h"
#include "landscapes.h"
#include "esp_err.h"

enum { CONTROL_PLAY_QUEUE = 6 };

typedef struct {
    uint8_t x, y;
    bool feed, burst, calibrate;
    uint8_t play_count, play_size[CONTROL_PLAY_QUEUE];
    uint8_t play[CONTROL_PLAY_QUEUE][PLAY_PACKET_BYTES];
} control_actions_t;

typedef struct {
    int8_t live, saved;
} display_offset_t;

enum {
    CONTROL_SETTINGS = 1,
    CONTROL_ACTION = 2,
    CONTROL_SPRITE = 3,
    CONTROL_FIREWORKS = 5,
    CONTROL_LANDSCAPE = 6,
    CONTROL_CLOUDS = 7,
    CONTROL_DAY_CYCLE = 8,
    CONTROL_COMMUNITY = 9,
    CLOUDS_PROTOCOL = 12,
    DAY_CYCLE_PROTOCOL = 14,
    CONTROL_DISPLAY_OFFSET = 10,
    DISPLAY_OFFSET_PROTOCOL = 18,
};

esp_err_t control_start(void);
bool control_snapshot(aquarium_settings_t *settings, aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS],
                      uint32_t *revision, control_actions_t *actions, fireworks_settings_t *fireworks,
                      landscape_settings_t landscapes[LANDSCAPE_COUNT], uint8_t *hidden_clouds,
                      uint8_t *day_cycle, display_offset_t *offset);
esp_err_t control_apply(uint8_t kind, const uint8_t *payload, size_t length);
bool control_settings_valid(const aquarium_settings_t *settings);
esp_err_t control_object_read(unsigned target, aquarium_sprite_t *sprite);
esp_err_t control_object_write(unsigned target, const aquarium_sprite_t *sprite);
void control_next_plants(void);
