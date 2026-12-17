#pragma once

#include "aquarium.h"
#include "esp_err.h"

enum {
    STUDIO_PROTOCOL = 7,
    STUDIO_COMMAND = 4,
    STUDIO_REPLY = 0x70,
    STUDIO_CHUNK = 1400,
    STUDIO_PACKET = 21 + STUDIO_CHUNK,
    STUDIO_REPLY_HEADER = 7,
    STUDIO_REPLY_BYTES = STUDIO_REPLY_HEADER + 1 + STUDIO_CHUNK,
    STUDIO_OBJECT_PROTOCOL = 11,
    OBJECT_FISH_FIRST = 1,
    OBJECT_FISH_LAST = 6,
    OBJECT_CRAB = 7,
    OBJECT_JELLYFISH = 10,
    OBJECT_TRAIN,
    OBJECT_SAILBOAT,
    OBJECT_LEAF,
    OBJECT_SHIP,
    OBJECT_KITE,
    OBJECT_LANTERN,
    OBJECT_FIREWORK,
    OBJECT_MOUNTAIN,
    OBJECT_LIMIT,
};

esp_err_t studio_mount(void);
size_t studio_request(const uint8_t *packet, size_t length, uint8_t reply[1 + STUDIO_CHUNK]);
bool studio_storage_ready(void);
void studio_relay_clock(uint32_t seconds);
void studio_frame(aquarium_settings_t *settings, const aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS],
                  bool sprites_changed);
void studio_paint(aquarium_row_t *frame, uint8_t scene);
unsigned studio_scene_object(uint8_t scene);
