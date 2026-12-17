#include "control.h"
#include "community.h"
#include "display.h"
#include "remote.h"
#include "studio.h"
#include "ota.h"

#include <stdio.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "prism_control";
static const char wifi_password[] = CONFIG_PRISMFISH_AP_PASSWORD;
_Static_assert(sizeof(wifi_password) >= 9 && sizeof(wifi_password) <= 64,
               "Hotspot password must be 8-63 bytes");
static const char *const sprite_keys[AQUARIUM_ASSET_SLOTS] = {"fish0",  "fish1", "fish2",
                                                              "plant0", "bird0", "sign0"};
static aquarium_settings_t settings = {12,          65, 0,       60,         1, 1, 1, SCENE_AQUARIUM,
                                       SKY_SUNRISE, 1,  SKY_DAY, CITY_SUNSET};
static fireworks_settings_t fireworks_options = {FIREWORKS_RANDOM, 0, 2, 3, 4, 255, 164, 83};
static landscape_settings_t landscape_options[LANDSCAPE_COUNT];
static uint8_t clouds_hidden, day_cycle_scenes;
static const char clouds_key[] = "clouds_hidden";
static const char day_cycle_key[] = "day_cycle";
static const char community_key[] = "public_tank";
static const char display_offset_key[] = "lcd_y_offset";
static display_offset_t display_offset = {DISPLAY_OFFSET_DEFAULT, DISPLAY_OFFSET_DEFAULT};
typedef struct {
    aquarium_settings_t settings;
    fireworks_settings_t fireworks;
    landscape_settings_t landscapes[LANDSCAPE_COUNT];
} saved_preferences_t;
static aquarium_sprite_t saved_sprites[AQUARIUM_ASSET_SLOTS];
static uint32_t sprite_revision = 1;
static control_actions_t pending;
static StaticSemaphore_t state_storage;
static SemaphoreHandle_t state_lock;
static nvs_handle_t store;
static bool store_open;

_Static_assert(sizeof(aquarium_settings_t) == 12, "Settings wire format");
_Static_assert(sizeof(community_options_t) == 3, "Live tank settings wire format");
_Static_assert(sizeof(display_offset_t) == 2, "Display offset wire format");
_Static_assert(sizeof(fireworks_settings_t) == 8, "Fireworks wire format");
_Static_assert(sizeof(landscape_settings_t) == 16, "Landscape wire format");
_Static_assert(offsetof(aquarium_settings_t, scene) == AQUARIUM_LEGACY_SETTINGS_BYTES,
               "Legacy settings prefix");
_Static_assert(offsetof(aquarium_settings_t, mountains) == AQUARIUM_SKY_SETTINGS_BYTES,
               "Sky settings prefix");
_Static_assert(offsetof(aquarium_settings_t, city) == AQUARIUM_LANDSCAPE_SETTINGS_BYTES,
               "Landscape settings prefix");
_Static_assert(sizeof(aquarium_sprite_t) == 432, "Sprite wire format");

extern const uint8_t page_start[] asm("_binary_index_html_start");
extern const uint8_t page_end[] asm("_binary_index_html_end");
extern const uint8_t css_start[] asm("_binary_app_css_start");
extern const uint8_t css_end[] asm("_binary_app_css_end");
extern const uint8_t theme_css_start[] asm("_binary_theme_css_start");
extern const uint8_t theme_css_end[] asm("_binary_theme_css_end");
extern const uint8_t js_start[] asm("_binary_app_js_start");
extern const uint8_t js_end[] asm("_binary_app_js_end");
extern const uint8_t studio_js_start[] asm("_binary_studio_js_start");
extern const uint8_t studio_js_end[] asm("_binary_studio_js_end");
extern const uint8_t landscape_js_start[] asm("_binary_landscapes_js_start");
extern const uint8_t landscape_js_end[] asm("_binary_landscapes_js_end");

typedef struct {
    const uint8_t *start, *end;
    const char *type;
} web_asset_t;

static web_asset_t page = {page_start, page_end, "text/html; charset=utf-8"};
static web_asset_t css = {css_start, css_end, "text/css; charset=utf-8"};
static web_asset_t theme_css = {theme_css_start, theme_css_end, "text/css; charset=utf-8"};
static web_asset_t js = {js_start, js_end, "text/javascript; charset=utf-8"};
static web_asset_t studio_js = {studio_js_start, studio_js_end, "text/javascript; charset=utf-8"};
static web_asset_t landscape_js = {landscape_js_start, landscape_js_end, "text/javascript; charset=utf-8"};

bool control_settings_valid(const aquarium_settings_t *value)
{
    return value->fish_count <= AQUARIUM_MAX_FISH && value->bubbles <= 100 &&
           value->plants <= AQUARIUM_CUSTOM_PLANTS && value->brightness >= 5 && value->brightness <= 100 &&
           value->current <= 3 && value->rotate <= 1 && value->mirror <= 1 && value->scene < SCENE_COUNT &&
           value->sky <= SKY_RAIN && value->mountains <= 1 && value->grass <= SKY_RAIN &&
           value->city <= CITY_NIGHT;
}

static bool valid_fireworks(const fireworks_settings_t *value)
{
    return value->kind <= FIREWORKS_PRISM && value->palette <= FIREWORKS_PRISM_COLOR && value->count >= 1 &&
           value->count <= 5 && value->size >= 1 && value->size <= 5 && value->interval <= 15;
}

static bool valid_sprite(const aquarium_sprite_t *value)
{
    for (int y = 0; y < AQUARIUM_SPRITE_HEIGHT; ++y) {
        for (int x = 0; x < AQUARIUM_SPRITE_WIDTH; ++x) {
            if (value->pixels[y][x] >= AQUARIUM_PALETTE)
                return false;
        }
    }
    return true;
}

static bool has_pixels(const aquarium_sprite_t *value)
{
    for (int y = 0; y < AQUARIUM_SPRITE_HEIGHT; ++y) {
        for (int x = 0; x < AQUARIUM_SPRITE_WIDTH; ++x) {
            if (value->pixels[y][x] != 0)
                return true;
        }
    }
    return false;
}

static uint8_t restore_sky_mask(const char *key)
{
    uint8_t value;
    return nvs_get_u8(store, key, &value) == ESP_OK && value <= SKY_SCENE_MASK ? value : 0;
}

static bool valid_community(community_options_t options)
{
    return options.visible <= COMMUNITY_LIMIT && options.fetch >= 1 && options.fetch <= COMMUNITY_LIMIT &&
           options.plants <= AQUARIUM_CUSTOM_PLANTS;
}

static bool valid_display_offset(int offset)
{
    return offset >= DISPLAY_OFFSET_MIN && offset <= DISPLAY_OFFSET_MAX;
}

static void restore_state(void)
{
    clouds_hidden = restore_sky_mask(clouds_key);
    day_cycle_scenes = restore_sky_mask(day_cycle_key);
    int8_t offset;
    if (nvs_get_i8(store, display_offset_key, &offset) == ESP_OK && valid_display_offset(offset)) {
        display_offset = (display_offset_t){offset, offset};
    }
    community_options_t community;
    size_t community_size = sizeof(community);
    if (nvs_get_blob(store, community_key, &community, &community_size) == ESP_OK &&
        community_size == sizeof(community) && valid_community(community))
        community_set_options(community);
    memcpy(landscape_options, landscape_defaults, sizeof(landscape_options));
    saved_preferences_t preferences;
    static const char *const keys[] = {"prefs9", "prefs8", "prefs7"};
    bool restored = false;
    for (unsigned revision = 0; revision < sizeof(keys) / sizeof(*keys); ++revision) {
        const size_t expected =
            revision == 2 ? offsetof(saved_preferences_t, landscapes) : sizeof(preferences);
        size_t length = expected;
        if (nvs_get_blob(store, keys[revision], &preferences, &length) != ESP_OK || length != expected ||
            !control_settings_valid(&preferences.settings) || !valid_fireworks(&preferences.fireworks))
            continue;
        if (expected == sizeof(preferences)) {
            for (unsigned i = 0; i < LANDSCAPE_COUNT; ++i) {
                if (landscape_settings_valid(LANDSCAPE_FIRST + i, &preferences.landscapes[i])) {
                    landscape_options[i] = preferences.landscapes[i];
                }
            }
            static const landscape_settings_t old_jellyfish = {
                3, 4, 4, 6, 0, 5, 0, 3, 4, 4, {103, 241, 219}, {164, 151, 251},
            };
            const unsigned jellyfish = SCENE_JELLYFISH - LANDSCAPE_FIRST;
            if (!memcmp(&landscape_options[jellyfish], &old_jellyfish, sizeof(old_jellyfish))) {
                landscape_options[jellyfish] = landscape_defaults[jellyfish];
            }
        }
        settings = preferences.settings;
        fireworks_options = preferences.fireworks;
        restored = true;
        break;
    }
    static const struct {
        const char *key;
        size_t length;
    } revisions[] = {
        {"prefs6", sizeof(aquarium_settings_t)}, {"prefs5", sizeof(aquarium_settings_t)},
        {"prefs4", sizeof(aquarium_settings_t)}, {"prefs3", AQUARIUM_LANDSCAPE_SETTINGS_BYTES},
        {"prefs2", AQUARIUM_SKY_SETTINGS_BYTES}, {"prefs1", AQUARIUM_LEGACY_SETTINGS_BYTES},
    };
    for (size_t i = 0; !restored && i < sizeof(revisions) / sizeof(*revisions); ++i) {
        aquarium_settings_t saved = settings;
        size_t bytes = revisions[i].length;
        if (nvs_get_blob(store, revisions[i].key, &saved, &bytes) == ESP_OK && bytes == revisions[i].length &&
            control_settings_valid(&saved)) {
            settings = saved;
            break;
        }
    }
    for (int slot = 0; slot < AQUARIUM_ASSET_SLOTS; ++slot) {
        aquarium_sprite_t sprite;
        size_t bytes = sizeof(sprite);
        if (nvs_get_blob(store, sprite_keys[slot], &sprite, &bytes) == ESP_OK && bytes == sizeof(sprite) &&
            valid_sprite(&sprite)) {
            saved_sprites[slot] = sprite;
        }
    }
}

static esp_err_t save_blob(const char *key, const void *value, size_t size)
{
    if (!store_open)
        return ESP_ERR_INVALID_STATE;
    const esp_err_t result = nvs_set_blob(store, key, value, size);
    return result == ESP_OK ? nvs_commit(store) : result;
}

bool control_snapshot(aquarium_settings_t *out, aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS],
                      uint32_t *revision, control_actions_t *actions, fireworks_settings_t *fireworks,
                      landscape_settings_t landscapes[LANDSCAPE_COUNT], uint8_t *hidden_clouds,
                      uint8_t *day_cycle, display_offset_t *offset)
{
    if (state_lock)
        xSemaphoreTake(state_lock, portMAX_DELAY);
    *out = settings;
    if (fireworks)
        *fireworks = fireworks_options;
    if (landscapes)
        memcpy(landscapes, landscape_options, sizeof(landscape_options));
    *hidden_clouds = clouds_hidden;
    *day_cycle = day_cycle_scenes;
    *offset = display_offset;
    if (actions) {
        *actions = pending;
        pending = (control_actions_t){0};
    }
    const bool updated = *revision != sprite_revision;
    if (updated) {
        memcpy(sprites, saved_sprites, sizeof(saved_sprites));
        *revision = sprite_revision;
    }
    if (state_lock)
        xSemaphoreGive(state_lock);
    return updated;
}

void control_next_plants(void)
{
    if (state_lock)
        xSemaphoreTake(state_lock, portMAX_DELAY);
    const unsigned count = has_pixels(&saved_sprites[AQUARIUM_PLANT_SLOT]) ? 5 : 4;
    settings.plants = (settings.plants + 1) % count;
    if (state_lock)
        xSemaphoreGive(state_lock);
}

static esp_err_t send_asset(httpd_req_t *req)
{
    const web_asset_t *asset = req->user_ctx;
    httpd_resp_set_type(req, asset->type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; img-src 'self' data:; style-src 'self'; frame-ancestors 'none'");
    return httpd_resp_send(req, (const char *)asset->start, (uintptr_t)asset->end - (uintptr_t)asset->start);
}

bool control_receive_packet(httpd_req_t *req, void *buffer, size_t size)
{
    char host[24];
    char content_type[32];
    if (httpd_req_get_hdr_value_str(req, "Host", host, sizeof(host)) != ESP_OK ||
        (strcmp(host, "192.168.4.1") != 0 && strcmp(host, "192.168.4.1:80") != 0) ||
        req->content_len != size ||
        httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) != ESP_OK ||
        strcmp(content_type, "application/octet-stream") != 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid packet length or type");
        return false;
    }
    size_t consumed = 0;
    while (consumed < size) {
        const int read = httpd_req_recv(req, (char *)buffer + consumed, size - consumed);
        if (read <= 0) {
            if (read == HTTPD_SOCK_ERR_TIMEOUT)
                httpd_resp_send_408(req);
            return false;
        }
        consumed += read;
    }
    return true;
}

static esp_err_t state_handler(httpd_req_t *req)
{
    aquarium_settings_t view;
    fireworks_settings_t fireworks;
    landscape_settings_t landscapes[LANDSCAPE_COUNT];
    uint8_t hidden_clouds, day_cycle;
    display_offset_t offset;
    bool occupied[AQUARIUM_ASSET_SLOTS];
    xSemaphoreTake(state_lock, portMAX_DELAY);
    view = settings;
    fireworks = fireworks_options;
    memcpy(landscapes, landscape_options, sizeof(landscapes));
    hidden_clouds = clouds_hidden;
    day_cycle = day_cycle_scenes;
    offset = display_offset;
    for (int i = 0; i < AQUARIUM_ASSET_SLOTS; ++i)
        occupied[i] = has_pixels(&saved_sprites[i]);
    xSemaphoreGive(state_lock);
    const community_options_t community = community_options();
    char response[1480];
    size_t written = snprintf(
        response, sizeof(response),
        "{\"fish\":%u,\"bubbles\":%u,\"plants\":%u,\"brightness\":%u,"
        "\"current\":%u,\"rotate\":%u,\"mirror\":%u,\"slots\":[%u,%u,%u],\"plant_custom\":%u,"
        "\"bird_custom\":%u,\"scene\":%u,\"sky\":%u,\"mountains\":%u,\"grass\":%u,"
        "\"city\":%u,\"sky_supported\":true,\"landscape_supported\":true,"
        "\"city_supported\":true,\"lantern_supported\":true,\"play_supported\":true,\"rain_supported\":true,"
        "\"studio_supported\":true,\"fireworks_supported\":true,\"fireworks\":[%u,%u,%u,%u,%u,%u,%u,%u],"
        "\"sign_custom\":%u,\"online\":true,\"landscapes_supported\":true,\"scenery_supported\":true,"
        "\"static_sprites_supported\":true,\"clouds_supported\":true,\"clouds_hidden\":%u,"
        "\"landscape_sunset_supported\":true,\"day_cycle_supported\":true,\"day_cycle\":%u,"
        "\"community_supported\":true,\"community_count\":%u,\"community_status\":%u,"
        "\"community_options\":[%u,%u,%u],\"display_offset\":%d,\"display_offset_saved\":%d,"
        "\"landscapes\":[",
        view.fish_count, view.bubbles, view.plants, view.brightness, view.current, view.rotate, view.mirror,
        occupied[0], occupied[1], occupied[2], occupied[AQUARIUM_PLANT_SLOT], occupied[AQUARIUM_BIRD_SLOT],
        view.scene, view.sky, view.mountains, view.grass, view.city, fireworks.kind, fireworks.palette,
        fireworks.count, fireworks.size, fireworks.interval, fireworks.red, fireworks.green, fireworks.blue,
        occupied[AQUARIUM_SIGN_SLOT], hidden_clouds, day_cycle, community_count(), community_status(),
        community.visible, community.fetch, community.plants, offset.live, offset.saved);
    for (unsigned i = 0; i < LANDSCAPE_COUNT; ++i) {
        const uint8_t *bytes = (const uint8_t *)&landscapes[i];
        for (unsigned j = 0; j < sizeof(landscapes[i]); ++j) {
            written += snprintf(response + written, sizeof(response) - written, "%s%s%u", i && !j ? "," : "",
                                j ? "," : "[", bytes[j]);
        }
        response[written++] = ']';
    }
    memcpy(response + written, "]}", 3);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_sendstr(req, response);
}

static bool settings_packet_size(size_t length)
{
    return length == AQUARIUM_LEGACY_SETTINGS_BYTES || length == 1 + AQUARIUM_LEGACY_SETTINGS_BYTES ||
           length == AQUARIUM_SKY_SETTINGS_BYTES || length == 2 + AQUARIUM_SKY_SETTINGS_BYTES ||
           length == 2 + AQUARIUM_LANDSCAPE_SETTINGS_BYTES || length == 2 + sizeof(aquarium_settings_t);
}

static esp_err_t apply_settings(const uint8_t *packet, size_t length)
{
    if (!settings_packet_size(length))
        return ESP_ERR_INVALID_ARG;
    const unsigned mask_bytes = length >= 2 + AQUARIUM_SKY_SETTINGS_BYTES      ? 2
                                : length == 1 + AQUARIUM_LEGACY_SETTINGS_BYTES ? 1
                                                                               : 0;
    const size_t field_count = length - mask_bytes;
    unsigned mask = (1u << field_count) - 1;
    if (mask_bytes) {
        const unsigned supplied = packet[0] | (mask_bytes == 2 ? (unsigned)packet[1] << 8 : 0);
        if (!supplied || supplied > mask)
            return ESP_ERR_INVALID_ARG;
        mask = supplied;
    }
    xSemaphoreTake(state_lock, portMAX_DELAY);
    aquarium_settings_t next = settings;
    uint8_t *fields = (uint8_t *)&next;
    for (size_t i = 0; i < field_count; ++i) {
        if (mask & (1u << i))
            fields[i] = packet[mask_bytes + i];
    }
    const bool valid =
        control_settings_valid(&next) && (next.scene != SCENE_CUSTOM || studio_storage_ready());
    if (valid)
        settings = next;
    xSemaphoreGive(state_lock);
    return valid ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t apply_sky_switch(uint8_t kind, const uint8_t *packet, size_t length)
{
    if (length != 2 || packet[1] > 1)
        return ESP_ERR_INVALID_ARG;
    const uint8_t bit = aquarium_sky_scene_bit(packet[0]);
    if (!bit)
        return ESP_ERR_INVALID_ARG;
    const bool clouds = kind == CONTROL_CLOUDS;
    const bool set = clouds ? !packet[1] : packet[1];
    uint8_t *mask = clouds ? &clouds_hidden : &day_cycle_scenes;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    const uint8_t next = set ? *mask | bit : *mask & ~bit;
    esp_err_t result = ESP_OK;
    if (next != *mask) {
        result = nvs_set_u8(store, clouds ? clouds_key : day_cycle_key, next);
        if (result == ESP_OK)
            result = nvs_commit(store);
        if (result == ESP_OK)
            *mask = next;
    }
    xSemaphoreGive(state_lock);
    return result;
}

static esp_err_t apply_display_offset(const uint8_t *packet, size_t length)
{
    if (length != 2 || packet[0] > 1)
        return ESP_ERR_INVALID_ARG;
    const int value = packet[1] < 128 ? packet[1] : packet[1] - 256;
    if (!valid_display_offset(value))
        return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(state_lock, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    if (packet[0] && value != display_offset.saved) {
        result = nvs_set_i8(store, display_offset_key, value);
        if (result == ESP_OK)
            result = nvs_commit(store);
        if (result == ESP_OK)
            display_offset.saved = value;
    }
    if (result == ESP_OK)
        display_offset.live = value;
    xSemaphoreGive(state_lock);
    return result;
}

static bool valid_point(const uint8_t *xy)
{
    return xy[0] < AQUARIUM_WIDTH && xy[1] < AQUARIUM_HEIGHT;
}

esp_err_t control_object_read(unsigned target, aquarium_sprite_t *sprite)
{
    if (target >= OBJECT_FISH_FIRST && target <= OBJECT_FISH_LAST) {
        xSemaphoreTake(state_lock, portMAX_DELAY);
        *sprite = saved_sprites[target - OBJECT_FISH_FIRST];
        xSemaphoreGive(state_lock);
        return ESP_OK;
    }
    if (target != OBJECT_CRAB && (target < OBJECT_JELLYFISH || target >= OBJECT_LIMIT))
        return ESP_ERR_INVALID_ARG;
    char key[12];
    snprintf(key, sizeof(key), "object%u", target);
    size_t size = sizeof(*sprite);
    xSemaphoreTake(state_lock, portMAX_DELAY);
    const esp_err_t result = store_open ? nvs_get_blob(store, key, sprite, &size) : ESP_ERR_INVALID_STATE;
    xSemaphoreGive(state_lock);
    if (result == ESP_ERR_NVS_NOT_FOUND ||
        (result == ESP_OK && (size != sizeof(*sprite) || !valid_sprite(sprite)))) {
        memset(sprite, 0, sizeof(*sprite));
        return ESP_OK;
    }
    return result;
}

esp_err_t control_object_write(unsigned target, const aquarium_sprite_t *sprite)
{
    if (!valid_sprite(sprite))
        return ESP_ERR_INVALID_ARG;
    const bool native = target >= OBJECT_FISH_FIRST && target <= OBJECT_FISH_LAST;
    if (!native && target != OBJECT_CRAB && (target < OBJECT_JELLYFISH || target >= OBJECT_LIMIT))
        return ESP_ERR_INVALID_ARG;
    const unsigned slot = native ? target - OBJECT_FISH_FIRST : 0;
    char key[12];
    snprintf(key, sizeof(key), "object%u", target);
    xSemaphoreTake(state_lock, portMAX_DELAY);
    const esp_err_t result = save_blob(native ? sprite_keys[slot] : key, sprite, sizeof(*sprite));
    if (result == ESP_OK) {
        ++sprite_revision;
        if (native) {
            saved_sprites[slot] = *sprite;
            if (slot == AQUARIUM_PLANT_SLOT) {
                if (has_pixels(sprite))
                    settings.plants = AQUARIUM_CUSTOM_PLANTS;
                else if (settings.plants == AQUARIUM_CUSTOM_PLANTS)
                    settings.plants = 3;
            }
        }
    }
    xSemaphoreGive(state_lock);
    return result;
}

static bool valid_play(const uint8_t *packet, size_t length)
{
    switch (packet[0]) {
        case PLAY_LANDSCAPE:
            return landscape_packet_valid(packet, length);
        case PLAY_FIREWORKS:
            return length == 3 && packet[1] < AQUARIUM_WIDTH && packet[2] < FIREWORKS_SKY_BOTTOM;
        case PLAY_ROUTE:
            if (length < 6 || length > PLAY_PACKET_BYTES || length % 2 || packet[1] >= 5)
                return false;
            for (size_t i = 2; i < length; i += 2) {
                if (!valid_point(packet + i))
                    return false;
            }
            return true;
        case PLAY_WIND:
        case PLAY_SIGNAL:
            return length == 2 && packet[1] <= 1;
        case PLAY_TOY:
        case PLAY_METEOR:
        case PLAY_FIREFLIES:
        case PLAY_LANTERN_GOLD:
        case PLAY_LANTERN_RED:
        case PLAY_LANTERN_PINK:
            return length == 3 && valid_point(packet + 1);
        default:
            return false;
    }
}

static bool play_in_scene(uint8_t action)
{
    switch (action) {
        case PLAY_TOY:
            return settings.scene == SCENE_AQUARIUM;
        case PLAY_ROUTE:
            return settings.scene == SCENE_SKY;
        case PLAY_METEOR:
            return settings.scene == SCENE_SKY &&
                   (settings.sky == SKY_NIGHT || (day_cycle_scenes & aquarium_sky_scene_bit(SCENE_SKY)));
        case PLAY_WIND:
            return settings.scene == SCENE_GRASS;
        case PLAY_FIREFLIES:
            return settings.scene == SCENE_GRASS &&
                   (settings.grass == SKY_NIGHT || (day_cycle_scenes & aquarium_sky_scene_bit(SCENE_GRASS)));
        case PLAY_SIGNAL:
            return settings.scene == SCENE_CITY;
        case PLAY_FIREWORKS:
            return settings.scene == SCENE_FIREWORKS;
        default:
            return settings.scene == SCENE_LANTERNS;
    }
}

esp_err_t control_apply(uint8_t kind, const uint8_t *payload, size_t length)
{
    enum { FEED = 1, BURST = 2, CALIBRATE = 3, SAVE = 4 };
    if (kind == CONTROL_SETTINGS)
        return apply_settings(payload, length);
    if (kind == CONTROL_CLOUDS || kind == CONTROL_DAY_CYCLE)
        return apply_sky_switch(kind, payload, length);
    if (kind == CONTROL_DISPLAY_OFFSET)
        return apply_display_offset(payload, length);
    if (kind == CONTROL_COMMUNITY) {
        if (length != 2 || payload[0] >= sizeof(community_options_t))
            return ESP_ERR_INVALID_ARG;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        const community_options_t current = community_options();
        community_options_t options = current;
        ((uint8_t *)&options)[payload[0]] = payload[1];
        esp_err_t result = ESP_OK;
        if (!valid_community(options)) {
            result = ESP_ERR_INVALID_ARG;
        } else if (memcmp(&current, &options, sizeof(options))) {
            result = save_blob(community_key, &options, sizeof(options));
            if (result == ESP_OK)
                community_set_options(options);
        }
        xSemaphoreGive(state_lock);
        return result;
    }
    if (kind == CONTROL_FIREWORKS) {
        fireworks_settings_t value;
        if (length != sizeof(value))
            return ESP_ERR_INVALID_ARG;
        memcpy(&value, payload, sizeof(value));
        if (!valid_fireworks(&value))
            return ESP_ERR_INVALID_ARG;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        fireworks_options = value;
        xSemaphoreGive(state_lock);
        return ESP_OK;
    }
    if (kind == CONTROL_LANDSCAPE) {
        landscape_settings_t value;
        if (length != 1 + sizeof(value) || payload[0] < LANDSCAPE_FIRST || payload[0] >= LANDSCAPE_END) {
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(&value, payload + 1, sizeof(value));
        if (!landscape_settings_valid(payload[0], &value))
            return ESP_ERR_INVALID_ARG;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        landscape_options[payload[0] - LANDSCAPE_FIRST] = value;
        xSemaphoreGive(state_lock);
        return ESP_OK;
    }
    if (kind == CONTROL_SPRITE && length == 1 + sizeof(aquarium_sprite_t) &&
        payload[0] < AQUARIUM_ASSET_SLOTS) {
        aquarium_sprite_t sprite;
        memcpy(&sprite, payload + 1, sizeof(sprite));
        return control_object_write(OBJECT_FISH_FIRST + payload[0], &sprite);
    }
    if (kind == CONTROL_ACTION && length && payload[0] >= PLAY_TOY) {
        if (!valid_play(payload, length))
            return ESP_ERR_INVALID_ARG;
        esp_err_t result = ESP_ERR_INVALID_STATE;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        if (payload[0] == PLAY_LANDSCAPE ? payload[1] != settings.scene : !play_in_scene(payload[0])) {
            result = ESP_ERR_INVALID_ARG;
        } else if (pending.play_count < CONTROL_PLAY_QUEUE) {
            const unsigned i = pending.play_count++;
            memcpy(pending.play[i], payload, length);
            pending.play_size[i] = length;
            result = ESP_OK;
        }
        xSemaphoreGive(state_lock);
        return result;
    }
    if (kind != CONTROL_ACTION || length != 3 || payload[0] < FEED || payload[0] > SAVE ||
        (payload[0] == FEED && !valid_point(payload + 1))) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(state_lock, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    switch (payload[0]) {
        case FEED:
            pending.feed = true;
            pending.x = payload[1];
            pending.y = payload[2];
            break;
        case BURST:
            pending.burst = true;
            break;
        case CALIBRATE:
            pending.calibrate = true;
            break;
        case SAVE: {
            saved_preferences_t preferences = {.settings = settings, .fireworks = fireworks_options};
            memcpy(preferences.landscapes, landscape_options, sizeof(landscape_options));
            result = save_blob("prefs9", &preferences, sizeof(preferences));
            break;
        }
    }
    xSemaphoreGive(state_lock);
    return result;
}

static esp_err_t apply_response(httpd_req_t *req, uint8_t kind, const uint8_t *payload, size_t length)
{
    const esp_err_t result = control_apply(kind, payload, length);
    if (result == ESP_ERR_INVALID_ARG)
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid packet");
    if (result != ESP_OK)
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Could not apply change");
    return httpd_resp_sendstr(req, "OK");
}

static esp_err_t settings_handler(httpd_req_t *req)
{
    uint8_t packet[2 + sizeof(aquarium_settings_t)];
    const size_t size = req->content_len;
    if (!settings_packet_size(size))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid settings size");
    if (!control_receive_packet(req, packet, size))
        return ESP_FAIL;
    return apply_response(req, CONTROL_SETTINGS, packet, size);
}

static esp_err_t sky_switch_handler(httpd_req_t *req)
{
    uint8_t packet[2];
    if (req->content_len != sizeof(packet))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid switch size");
    if (!control_receive_packet(req, packet, sizeof(packet)))
        return ESP_FAIL;
    return apply_response(req, (uint8_t)(uintptr_t)req->user_ctx, packet, sizeof(packet));
}

static esp_err_t community_handler(httpd_req_t *req)
{
    uint8_t packet[2];
    if (req->content_len != sizeof(packet))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid live tank settings size");
    if (!control_receive_packet(req, packet, sizeof(packet)))
        return ESP_FAIL;
    return apply_response(req, CONTROL_COMMUNITY, packet, sizeof(packet));
}

static esp_err_t display_offset_handler(httpd_req_t *req)
{
    uint8_t packet[2];
    if (req->content_len != sizeof(packet))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid offset size");
    if (!control_receive_packet(req, packet, sizeof(packet)))
        return ESP_FAIL;
    return apply_response(req, CONTROL_DISPLAY_OFFSET, packet, sizeof(packet));
}

static esp_err_t fireworks_handler(httpd_req_t *req)
{
    uint8_t packet[sizeof(fireworks_settings_t)];
    if (!control_receive_packet(req, packet, sizeof(packet)))
        return ESP_FAIL;
    return apply_response(req, CONTROL_FIREWORKS, packet, sizeof(packet));
}

static esp_err_t landscape_handler(httpd_req_t *req)
{
    uint8_t packet[1 + sizeof(landscape_settings_t)];
    if (!control_receive_packet(req, packet, sizeof(packet)))
        return ESP_FAIL;
    return apply_response(req, CONTROL_LANDSCAPE, packet, sizeof(packet));
}

static esp_err_t sprite_handler(httpd_req_t *req)
{
    int slot = AQUARIUM_PLANT_SLOT;
    if (strcmp(req->uri, "/api/sign") == 0) {
        slot = AQUARIUM_SIGN_SLOT;
    } else if (strcmp(req->uri, "/api/bird") == 0) {
        slot = AQUARIUM_BIRD_SLOT;
    } else if (strcmp(req->uri, "/api/plant") != 0) {
        const char *slot_name = req->uri + strlen("/api/fish/");
        if (strlen(slot_name) != 1 || slot_name[0] < '0' || slot_name[0] >= '0' + AQUARIUM_SLOTS) {
            return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Invalid fish slot");
        }
        slot = slot_name[0] - '0';
    }
    if (req->method == HTTP_GET) {
        aquarium_sprite_t sprite;
        xSemaphoreTake(state_lock, portMAX_DELAY);
        sprite = saved_sprites[slot];
        xSemaphoreGive(state_lock);
        httpd_resp_set_type(req, "application/octet-stream");
        httpd_resp_set_hdr(req, "Cache-Control", "no-store");
        return httpd_resp_send(req, (const char *)&sprite, sizeof(sprite));
    }
    uint8_t packet[1 + sizeof(aquarium_sprite_t)] = {slot};
    if (!control_receive_packet(req, packet + 1, sizeof(packet) - 1))
        return ESP_FAIL;
    return apply_response(req, CONTROL_SPRITE, packet, sizeof(packet));
}

static esp_err_t action_handler(httpd_req_t *req)
{
    uint8_t action[PLAY_PACKET_BYTES];
    const size_t size = req->content_len;
    if (size < 2 || size > sizeof(action))
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid action size");
    if (!control_receive_packet(req, action, size))
        return ESP_FAIL;
    return apply_response(req, CONTROL_ACTION, action, size);
}

static esp_err_t studio_handler(httpd_req_t *req)
{
    uint8_t packet[STUDIO_PACKET], reply[1 + STUDIO_CHUNK];
    if (!req->content_len || req->content_len > sizeof(packet)) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid studio packet length");
    }
    if (!control_receive_packet(req, packet, req->content_len))
        return ESP_FAIL;
    const size_t size = studio_request(packet, req->content_len, reply);
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)reply, size);
}

static esp_err_t only_hotspot(httpd_handle_t server, int socket)
{
    struct sockaddr_storage local = {0};
    socklen_t size = sizeof(local);
    if (getsockname(socket, (struct sockaddr *)&local, &size) != 0)
        return ESP_FAIL;
    if (local.ss_family == AF_INET) {
        const struct sockaddr_in *address = (const struct sockaddr_in *)&local;
        if (ntohl(address->sin_addr.s_addr) == 0xc0a80401)
            return ESP_OK;
    }
#if CONFIG_LWIP_IPV6
    if (local.ss_family == AF_INET6) {
        const struct sockaddr_in6 *address = (const struct sockaddr_in6 *)&local;
        static const uint8_t mapped_ap_address[16] = {[10] = 0xff, 0xff, 192, 168, 4, 1};
        if (!memcmp(address->sin6_addr.s6_addr, mapped_ap_address, sizeof(mapped_ap_address)))
            return ESP_OK;
    }
#endif
    return ESP_FAIL;
}

esp_err_t control_start(void)
{
    state_lock = xSemaphoreCreateMutexStatic(&state_storage);
    ESP_RETURN_ON_ERROR(nvs_flash_init(), TAG, "NVS initialization");
    firmware_ota_init();
    ESP_RETURN_ON_ERROR(nvs_open("prism_aquarium", NVS_READWRITE, &store), TAG, "NVS aquarium namespace");
    store_open = true;
    restore_state();
    if (settings.scene == SCENE_CUSTOM && !studio_storage_ready())
        settings.scene = SCENE_AQUARIUM;

    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "network interfaces");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "network event loop");
    ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_ap(), ESP_ERR_NO_MEM, TAG, "AP interface");
    esp_netif_t *station = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(station, ESP_ERR_NO_MEM, TAG, "station interface");
    const wifi_init_config_t wifi_init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wifi_init), TAG, "Wi-Fi driver");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi storage");

    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP), TAG, "device Wi-Fi address");
    wifi_config_t wifi = {.ap = {.channel = 1, .authmode = WIFI_AUTH_WPA2_PSK, .max_connection = 3}};
    snprintf((char *)wifi.ap.ssid, sizeof(wifi.ap.ssid), "PrismFish-%02X%02X", mac[4], mac[5]);
    memcpy(wifi.ap.password, wifi_password, sizeof(wifi_password));
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "simultaneous AP and station");
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &wifi), TAG, "Wi-Fi access point configuration");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi access point start");

    static const httpd_uri_t routes[] = {
        {.uri = "/", .method = HTTP_GET, .handler = send_asset, .user_ctx = &page},
        {.uri = "/app.css", .method = HTTP_GET, .handler = send_asset, .user_ctx = &css},
        {.uri = "/theme.css", .method = HTTP_GET, .handler = send_asset, .user_ctx = &theme_css},
        {.uri = "/app.js", .method = HTTP_GET, .handler = send_asset, .user_ctx = &js},
        {.uri = "/studio.js", .method = HTTP_GET, .handler = send_asset, .user_ctx = &studio_js},
        {.uri = "/landscapes.js", .method = HTTP_GET, .handler = send_asset, .user_ctx = &landscape_js},
        {.uri = "/api/state", .method = HTTP_GET, .handler = state_handler},
        {.uri = "/api/settings", .method = HTTP_PUT, .handler = settings_handler},
        {.uri = "/api/clouds",
         .method = HTTP_PUT,
         .handler = sky_switch_handler,
         .user_ctx = (void *)CONTROL_CLOUDS},
        {.uri = "/api/day-cycle",
         .method = HTTP_PUT,
         .handler = sky_switch_handler,
         .user_ctx = (void *)CONTROL_DAY_CYCLE},
        {.uri = "/api/community", .method = HTTP_PUT, .handler = community_handler},
        {.uri = "/api/display-offset", .method = HTTP_PUT, .handler = display_offset_handler},
        {.uri = "/api/fireworks", .method = HTTP_PUT, .handler = fireworks_handler},
        {.uri = "/api/landscapes", .method = HTTP_PUT, .handler = landscape_handler},
        {.uri = "/api/action", .method = HTTP_POST, .handler = action_handler},
        {.uri = "/api/studio", .method = HTTP_POST, .handler = studio_handler},
        {.uri = "/api/fish/*", .method = HTTP_GET, .handler = sprite_handler},
        {.uri = "/api/fish/*", .method = HTTP_PUT, .handler = sprite_handler},
        {.uri = "/api/plant", .method = HTTP_GET, .handler = sprite_handler},
        {.uri = "/api/plant", .method = HTTP_PUT, .handler = sprite_handler},
        {.uri = "/api/bird", .method = HTTP_GET, .handler = sprite_handler},
        {.uri = "/api/bird", .method = HTTP_PUT, .handler = sprite_handler},
        {.uri = "/api/sign", .method = HTTP_GET, .handler = sprite_handler},
        {.uri = "/api/sign", .method = HTTP_PUT, .handler = sprite_handler},
        {.uri = "/api/network", .method = HTTP_GET, .handler = remote_network_get},
        {.uri = "/api/network", .method = HTTP_PUT, .handler = remote_network_put},
    };
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.uri_match_fn = httpd_uri_match_wildcard;
    config.open_fn = only_hotspot;
    config.max_uri_handlers = sizeof(routes) / sizeof(*routes);
    config.stack_size = 8192;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 3;
    httpd_handle_t httpd = NULL;
    ESP_RETURN_ON_ERROR(httpd_start(&httpd, &config), TAG, "HTTP server");
    for (size_t i = 0; i < sizeof(routes) / sizeof(*routes); ++i) {
        const esp_err_t result = httpd_register_uri_handler(httpd, &routes[i]);
        if (result != ESP_OK) {
            httpd_stop(httpd);
            return result;
        }
    }
    ESP_LOGI(TAG, "Wi-Fi: %s | http://192.168.4.1", (const char *)wifi.ap.ssid);
    const esp_err_t remote_status = remote_start(station);
    if (remote_status != ESP_OK)
        ESP_LOGW(TAG, "Remote control unavailable: %s", esp_err_to_name(remote_status));
    return remote_status;
}
