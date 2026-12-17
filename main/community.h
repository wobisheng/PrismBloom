#pragma once

#include "aquarium.h"

enum {
    COMMUNITY_RELAY_PROTOCOL = 15,
    COMMUNITY_PROTOCOL = 16,
    COMMUNITY_OPTIONS_PROTOCOL = 17,
    COMMUNITY_LIMIT = 50,
    COMMUNITY_RELAY_CURSOR_BYTES = 6,
    COMMUNITY_STATUS_BYTES = 2,
    COMMUNITY_PIXELS = AQUARIUM_SPRITE_WIDTH * AQUARIUM_SPRITE_HEIGHT / 2,
};

enum {
    COMMUNITY_WAITING,
    COMMUNITY_NO_CARD,
    COMMUNITY_NO_WIFI,
    COMMUNITY_CLOCK,
    COMMUNITY_SYNCING,
    COMMUNITY_READY,
    COMMUNITY_CACHED,
    COMMUNITY_FAILED,
    COMMUNITY_EMPTY,
    COMMUNITY_CARD_ERROR,
};

typedef struct {
    uint32_t id, source;
    uint16_t palette[AQUARIUM_PALETTE];
    uint8_t pixels[COMMUNITY_PIXELS];
} community_fish_t;

typedef struct {
    uint8_t visible, fetch, plants;
} community_options_t;

community_options_t community_options(void);
void community_set_options(community_options_t options);
void community_start(void);
void community_set_active(bool active);
bool community_active(void);
unsigned community_count(void);
unsigned community_status(void);
bool community_lookup(uint32_t id, uint32_t source, community_fish_t *out);
void community_add(const community_fish_t *fish);
void community_publish(const community_fish_t *records, unsigned total);
unsigned community_keep_cached(community_fish_t *records, unsigned total, unsigned target);
void community_draw(aquarium_row_t *frame, unsigned desired);
