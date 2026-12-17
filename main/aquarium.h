#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum {
    AQUARIUM_WIDTH = 120,
    AQUARIUM_HEIGHT = 120,
    AQUARIUM_FRAME_RATE = 12,
    AQUARIUM_MAX_FISH = 18,
    AQUARIUM_SLOTS = 3,
    AQUARIUM_PLANT_SLOT = AQUARIUM_SLOTS,
    AQUARIUM_BIRD_SLOT,
    AQUARIUM_SIGN_SLOT,
    AQUARIUM_ASSET_SLOTS,
    AQUARIUM_CUSTOM_PLANTS = 4,
    SCENE_AQUARIUM = 0,
    SCENE_SKY,
    SCENE_GRASS,
    SCENE_CITY,
    SCENE_LANTERNS,
    SCENE_CUSTOM,
    SCENE_FIREWORKS,
    SCENE_AURORA,
    SCENE_JELLYFISH,
    SCENE_TRAIN,
    SCENE_LIGHTHOUSE,
    SCENE_AUTUMN,
    SCENE_SPACE,
    SCENE_COMMUNITY,
    SCENE_COUNT,
    SKY_SCENE_MASK = 0x3f,
    DAY_CYCLE_MS = 60000,
    SKY_SUNRISE = 0,
    SKY_SUNSET,
    SKY_NIGHT,
    SKY_DAY,
    SKY_RAIN,
    CITY_SUNSET = 0,
    CITY_HAZE,
    CITY_CLEAR,
    CITY_SUNRISE,
    CITY_RAIN,
    CITY_NIGHT,
    AQUARIUM_LEGACY_SETTINGS_BYTES = 7,
    AQUARIUM_SKY_SETTINGS_BYTES = 9,
    AQUARIUM_LANDSCAPE_SETTINGS_BYTES = 11,
    AQUARIUM_SPRITE_WIDTH = 24,
    AQUARIUM_SPRITE_HEIGHT = 16,
    AQUARIUM_PALETTE = 16,
};
enum {
    PLAY_TOY = 5,
    PLAY_ROUTE,
    PLAY_METEOR,
    PLAY_WIND,
    PLAY_FIREFLIES,
    PLAY_SIGNAL,
    PLAY_LANTERN_GOLD,
    PLAY_LANTERN_RED,
    PLAY_LANTERN_PINK,
    PLAY_FIREWORKS,
    PLAY_LANDSCAPE,
    PLAY_ROUTE_POINTS = 20,
    PLAY_PACKET_BYTES = 2 + 2 * PLAY_ROUTE_POINTS,
};
typedef uint16_t aquarium_row_t[AQUARIUM_WIDTH];

typedef struct {
    uint8_t fish_count, bubbles, plants, brightness, current, rotate, mirror;
    uint8_t scene, sky;
    uint8_t mountains, grass;
    uint8_t city;
} aquarium_settings_t;

static inline uint8_t aquarium_sky_scene_bit(uint8_t scene)
{
    switch (scene) {
        case SCENE_SKY:
            return 1 << 0;
        case SCENE_GRASS:
            return 1 << 1;
        case SCENE_CITY:
            return 1 << 2;
        case SCENE_TRAIN:
            return 1 << 3;
        case SCENE_LIGHTHOUSE:
            return 1 << 4;
        case SCENE_AUTUMN:
            return 1 << 5;
        default:
            return 0;
    }
}

enum {
    FIREWORKS_RANDOM,
    FIREWORKS_CHRYSANTHEMUM,
    FIREWORKS_RING,
    FIREWORKS_WILLOW,
    FIREWORKS_PEONY,
    FIREWORKS_HEART,
    FIREWORKS_PRISM,
    FIREWORKS_CUSTOM_COLOR = 6,
    FIREWORKS_PRISM_COLOR,
    FIREWORKS_SKY_BOTTOM = 86,
};
typedef struct {
    uint8_t kind, palette, count, size, interval, red, green, blue;
} fireworks_settings_t;

typedef struct {
    uint8_t palette[AQUARIUM_PALETTE][3];
    uint8_t pixels[AQUARIUM_SPRITE_HEIGHT][AQUARIUM_SPRITE_WIDTH];
} aquarium_sprite_t;

void aquarium_init(uint32_t seed);
void aquarium_set_sprites(const aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS]);
void aquarium_set_crab_sprite(const aquarium_sprite_t *sprite);
void aquarium_set_scene_sprite(uint8_t scene, const aquarium_sprite_t *sprite);
void aquarium_feed(int x, int y);
void aquarium_bubble_burst(void);
void aquarium_play(const uint8_t *packet, size_t length);
void aquarium_step(const aquarium_settings_t *settings);
void fireworks_step(const fireworks_settings_t *settings, bool active);
aquarium_row_t *aquarium_render(const aquarium_settings_t *settings, bool calibrating, uint8_t clouds_hidden,
                                int cycle_ms, void (*paint_background)(aquarium_row_t *frame, uint8_t scene));
