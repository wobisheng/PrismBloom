#include "studio.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include "control.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define SD_ROOT "/tf"
#define LIB_DIR SD_ROOT "/PRISM"

enum {
    KEY_BYTES = 8,
    TITLE_BYTES = 32,
    HEADER = 40,
    PALETTE = 48,
    MAX_FRAMES = 60,
    CANVAS_SIDE = 60,
    CANVAS_FRAME = CANVAS_SIDE * CANVAS_SIDE / 2,
    SPRITE_FRAME = AQUARIUM_SPRITE_WIDTH * AQUARIUM_SPRITE_HEIGHT / 2,
    TARGET_CUSTOM = 0,
    TARGET_FISH = 1,
    TARGET_CRAB = 7,
    TARGET_OVERLAY = 8,
    TARGET_SHOW = 9,
    TARGET_NEW_SPRITE = OBJECT_JELLYFISH,
    LEGACY_BINDINGS = TARGET_NEW_SPRITE,
    BINDINGS = OBJECT_LIMIT,
    ENTRY = KEY_BYTES + TITLE_BYTES + 4,
    CAPSULE_BYTES = sizeof(aquarium_settings_t) + (TARGET_OVERLAY - TARGET_FISH + 1) * KEY_BYTES,
    OBJECT_CAPSULE_BYTES = CAPSULE_BYTES + KEY_BYTES,
    LANDSCAPE_CAPSULE_BYTES = OBJECT_CAPSULE_BYTES + sizeof(landscape_settings_t),
    SHOW_LINE = 3 + sizeof(aquarium_settings_t) + KEY_BYTES,
    MAX_STEPS = 16,
    OK = 0,
    MISSING,
    BAD_PACKET,
    IO_ERROR,
    NO_CARD,
    BUSY,
    INFO = 0,
    LIST,
    READ,
    WRITE,
    DELETE,
    BIND,
    THEME = 7,
    CLOCK,
    CANCEL_UPLOAD,
    READ_OBJECT,
    WRITE_OBJECT,
};

typedef char key_t8[KEY_BYTES + 1];
typedef struct {
    uint8_t bytes[HEADER];
    unsigned frames, fps, size;
} item_header_t;
typedef struct {
    key_t8 key;
    item_header_t head;
    unsigned frame;
    bool valid;
    int64_t start;
} track_t;
typedef struct {
    uint8_t bytes[MAX_STEPS][SHOW_LINE];
    unsigned count, current;
    uint16_t at;
    int64_t since;
    int64_t day;
    bool running;
    key_t8 key;
} show_t;

static SemaphoreHandle_t lock;
static StaticSemaphore_t lock_storage;
static bool mounted;
static key_t8 bindings[BINDINGS];
static track_t tracks[BINDINGS];
static show_t show;
static struct {
    key_t8 key;
    uint32_t nonce, next, total;
    int64_t last;
} upload;
static int16_t timezone_minutes;
static aquarium_sprite_t drawn_sprites[TARGET_CRAB];
static aquarium_sprite_t landscape_sprite;
static uint8_t canvas[CANVAS_FRAME];
static uint16_t canvas_palette[16];
static bool canvas_valid;

static unsigned read16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}
static uint32_t read32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static void put16(uint8_t *p, unsigned value)
{
    p[0] = value;
    p[1] = value >> 8;
}
static void put32(uint8_t *p, uint32_t value)
{
    put16(p, value);
    put16(p + 2, value >> 16);
}

unsigned studio_scene_object(uint8_t scene)
{
    if (scene >= SCENE_JELLYFISH && scene <= SCENE_SPACE)
        return OBJECT_JELLYFISH + scene - SCENE_JELLYFISH;
    switch (scene) {
        case SCENE_AQUARIUM:
        case SCENE_COMMUNITY:
            return OBJECT_CRAB;
        case SCENE_GRASS:
            return OBJECT_KITE;
        case SCENE_LANTERNS:
            return OBJECT_LANTERN;
        case SCENE_FIREWORKS:
            return OBJECT_FIREWORK;
        case SCENE_AURORA:
            return OBJECT_MOUNTAIN;
        default:
            return 0;
    }
}

static bool sprite_target(unsigned target)
{
    return (target >= TARGET_FISH && target <= TARGET_CRAB) ||
           (target >= TARGET_NEW_SPRITE && target < BINDINGS);
}

static bool valid_key(const char *id)
{
    if (!id[0] || !strchr("astp", id[0]))
        return false;
    for (unsigned i = 1; i < KEY_BYTES; ++i) {
        if (!id[i] || !strchr("0123456789abcdef", id[i]))
            return false;
    }
    return true;
}

static bool read_key(key_t8 key, const uint8_t *p, char type, bool allow_empty)
{
    memcpy(key, p, KEY_BYTES);
    key[KEY_BYTES] = '\0';
    static const char empty[KEY_BYTES];
    if (allow_empty && !memcmp(key, empty, sizeof(empty)))
        return true;
    return valid_key(key) && (!type || key[0] == type);
}

static void item_path(char path[32], const char *key, const char *ext)
{
    // FAT short names work on existing cards with ESP-IDF long names disabled.
    char name[KEY_BYTES + 1];
    for (unsigned i = 0; i < KEY_BYTES; ++i) {
        name[i] = key[i] >= 'a' && key[i] <= 'z' ? key[i] - 'a' + 'A' : key[i];
    }
    name[KEY_BYTES] = '\0';
    snprintf(path, 32, LIB_DIR "/%s.%s", name, ext);
}

static FILE *open_item(const char *key)
{
    char path[32];
    item_path(path, key, "PFX");
    FILE *file = fopen(path, "rb");
    if (!file) {
        item_path(path, key, "BAK");
        file = fopen(path, "rb");
    }
    return file;
}

static bool replace_item(const char *key, const char *ext)
{
    char source[32], dest[32], backup[32];
    item_path(source, key, ext);
    item_path(dest, key, "PFX");
    item_path(backup, key, "BAK");
    struct stat status;
    const bool exists = stat(dest, &status) == 0;
    if (exists) {
        unlink(backup);
        if (rename(dest, backup))
            return false;
    }
    if (rename(source, dest)) {
        if (exists)
            rename(backup, dest);
        return false;
    }
    unlink(backup);
    return true;
}

static bool item_header(FILE *file, char type, item_header_t *item)
{
    uint8_t *h = item->bytes;
    if (!file || fseek(file, 0, SEEK_SET) || fread(h, 1, HEADER, file) != HEADER || memcmp(h, "PFS1", 4) ||
        !h[4] || !memchr(h + 4, 0, TITLE_BYTES) || h[36] != (uint8_t)type)
        return false;
    item->fps = h[37];
    item->frames = h[38];
    if (type == 'a' || type == 's') {
        if (item->fps < 1 || item->fps > 12 || item->frames < 1 || item->frames > MAX_FRAMES)
            return false;
        item->size = HEADER + PALETTE + item->frames * (type == 'a' ? CANVAS_FRAME : SPRITE_FRAME);
    } else if (type == 'p') {
        if (item->frames < 1 || item->frames > MAX_STEPS)
            return false;
        item->size = HEADER + 2 + item->frames * SHOW_LINE;
    } else {
        if (h[39] > 2)
            return false;
        item->size = HEADER + (h[39] == 1   ? LANDSCAPE_CAPSULE_BYTES
                               : h[39] == 2 ? OBJECT_CAPSULE_BYTES
                                            : CAPSULE_BYTES);
    }
    const bool sized = !fseek(file, 0, SEEK_END) && ftell(file) == (long)item->size;
    return sized && !fseek(file, HEADER, SEEK_SET);
}

static bool file_exists(const char *key)
{
    FILE *file = open_item(key);
    if (!file)
        return false;
    fclose(file);
    return true;
}

static bool save_bindings(key_t8 next[BINDINGS])
{
    char path[32];
    item_path(path, "BINDINGS", "TMP");
    FILE *file = fopen(path, "wb");
    if (!file)
        return false;
    const bool written = fwrite(next, sizeof(bindings), 1, file) == 1;
    const int closed = fclose(file);
    if (!written || closed || !replace_item("BINDINGS", "TMP"))
        return false;
    memcpy(bindings, next, sizeof(bindings));
    return true;
}

static char target_type(unsigned target)
{
    if (target == TARGET_SHOW)
        return 'p';
    return target == TARGET_CUSTOM || target == TARGET_OVERLAY ? 'a' : 's';
}

esp_err_t studio_mount(void)
{
    enum { SD_CS = 4 };
    lock = xSemaphoreCreateMutexStatic(&lock_storage);
    gpio_set_level(SD_CS, 1);
    gpio_set_direction(SD_CS, GPIO_MODE_OUTPUT);
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.max_freq_khz = 10000;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = host.slot;
    slot.gpio_cs = SD_CS;
    const esp_vfs_fat_sdmmc_mount_config_t config = {
        .max_files = 6,
        .format_if_mount_failed = false,
    };
    sdmmc_card_t *card;
    const esp_err_t result = esp_vfs_fat_sdspi_mount(SD_ROOT, &host, &slot, &config, &card);
    if (result != ESP_OK)
        return result;
    if (mkdir(LIB_DIR, 0) && errno != EEXIST)
        return ESP_FAIL;
    mounted = true;
    FILE *clock_file = fopen(LIB_DIR "/CLOCK.TZ", "rb");
    if (clock_file) {
        uint8_t zone[2];
        if (fread(zone, sizeof(zone), 1, clock_file) == 1) {
            const int16_t offset = read16(zone);
            if (offset >= -840 && offset <= 840)
                timezone_minutes = offset;
        }
        fclose(clock_file);
    }
    FILE *file = open_item("BINDINGS");
    if (file) {
        key_t8 saved[BINDINGS];
        const unsigned count = fread(saved, sizeof(saved[0]), BINDINGS, file);
        for (unsigned i = 0; i < count; ++i) {
            if (!read_key(bindings[i], (const uint8_t *)saved[i], target_type(i), true))
                bindings[i][0] = 0;
        }
        fclose(file);
    }
    // Recover a committed file if power was lost between the two FAT renames.
    DIR *dir = opendir(LIB_DIR);
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir))) {
            if (strlen(entry->d_name) != 12 || strcmp(entry->d_name + 8, ".BAK"))
                continue;
            char base[9], path[32], backup[32];
            memcpy(base, entry->d_name, 8);
            base[8] = 0;
            item_path(path, base, "PFX");
            item_path(backup, base, "BAK");
            struct stat status;
            if (stat(path, &status))
                rename(backup, path);
        }
        closedir(dir);
    }
    return ESP_OK;
}

bool studio_storage_ready(void)
{
    return mounted;
}

void studio_relay_clock(uint32_t seconds)
{
    if (!mounted || seconds < 1700000000U || time(NULL) >= 1700000000)
        return;
    const struct timeval tv = {.tv_sec = seconds};
    settimeofday(&tv, NULL);
}

static size_t list_items(unsigned offset, uint8_t *reply)
{
    DIR *dir = opendir(LIB_DIR);
    if (!dir) {
        reply[0] = IO_ERROR;
        return 1;
    }
    struct dirent *record;
    unsigned visited = 0, count = 0;
    size_t size = 3;
    while ((record = readdir(dir))) {
        key_t8 key;
        if (strlen(record->d_name) != 12 || strcmp(record->d_name + 8, ".PFX"))
            continue;
        for (unsigned i = 0; i < KEY_BYTES; ++i) {
            const char c = record->d_name[i];
            key[i] = c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
        }
        key[KEY_BYTES] = 0;
        if (!valid_key(key) || visited++ < offset)
            continue;
        if (size + ENTRY > STUDIO_CHUNK + 1)
            break;
        FILE *file = open_item(key);
        if (!file)
            continue;
        item_header_t head;
        const bool valid = item_header(file, key[0], &head);
        fclose(file);
        if (!valid)
            continue;
        memcpy(reply + size, key, KEY_BYTES);
        memcpy(reply + size + KEY_BYTES, head.bytes + 4, TITLE_BYTES);
        put32(reply + size + KEY_BYTES + TITLE_BYTES, head.size);
        size += ENTRY;
        ++count;
    }
    closedir(dir);
    put16(reply + 1, record && count && visited < UINT16_MAX ? visited - 1 : UINT16_MAX);
    return size;
}

static uint8_t write_chunk(const char *key, const uint8_t *p, size_t length)
{
    const uint32_t nonce = read32(p), offset = read32(p + 4), total = read32(p + 8);
    const size_t count = length - 12;
    if (!nonce || total < HEADER || total > HEADER + PALETTE + MAX_FRAMES * CANVAS_FRAME || offset > total ||
        !count || count > total - offset)
        return BAD_PACKET;
    const int64_t now = esp_timer_get_time();
    const bool same = nonce == upload.nonce && !strcmp(key, upload.key);
    if (upload.last && now - upload.last < 30000000 && !same)
        return BUSY;
    if ((!same || !upload.last) && offset)
        return BAD_PACKET;
    if (same && upload.last && (offset != upload.next || total != upload.total))
        return BAD_PACKET;
    char path[32];
    item_path(path, key, "TMP");
    FILE *file = fopen(path, offset ? "ab" : "wb");
    if (!file)
        return IO_ERROR;
    const bool written = fwrite(p + 12, 1, count, file) == count;
    const int closed = fclose(file);
    if (!written || closed) {
        upload.last = 0;
        unlink(path);
        return IO_ERROR;
    }
    strcpy(upload.key, key);
    upload.nonce = nonce;
    upload.next = offset + count;
    upload.total = total;
    upload.last = now;
    if (upload.next != total)
        return OK;
    upload.last = 0;
    item_header_t header;
    file = fopen(path, "rb");
    const bool valid = item_header(file, key[0], &header);
    if (file)
        fclose(file);
    if (!valid) {
        unlink(path);
        return BAD_PACKET;
    }
    if (!replace_item(key, "TMP"))
        return IO_ERROR;
    for (unsigned i = 0; i < BINDINGS; ++i) {
        if (!strcmp(tracks[i].key, key))
            tracks[i].start = -1;
    }
    if (!strcmp(show.key, key))
        show.key[0] = 0;
    return OK;
}

static uint8_t change_binding(unsigned target, const uint8_t *id)
{
    key_t8 key, next[BINDINGS];
    if (target >= BINDINGS || !read_key(key, id, target_type(target), true))
        return BAD_PACKET;
    if (key[0] && !file_exists(key))
        return MISSING;
    memcpy(next, bindings, sizeof(next));
    strcpy(next[target], key);
    if (!save_bindings(next))
        return IO_ERROR;
    if (target == TARGET_SHOW)
        show = (show_t){0};
    return OK;
}

static uint8_t apply_theme(const char *key)
{
    FILE *file = open_item(key);
    if (!file)
        return MISSING;
    item_header_t header;
    uint8_t body[LANDSCAPE_CAPSULE_BYTES];
    const bool loaded = item_header(file, 't', &header) && fread(body, header.size - HEADER, 1, file) == 1;
    fclose(file);
    if (!loaded)
        return BAD_PACKET;
    aquarium_settings_t settings;
    memcpy(&settings, body, sizeof(settings));
    if (!control_settings_valid(&settings) || settings.scene == SCENE_CUSTOM)
        return BAD_PACKET;
    key_t8 next[BINDINGS];
    memcpy(next, bindings, sizeof(next));
    if (header.bytes[39] == 1) {
        if (settings.scene < LANDSCAPE_FIRST)
            return BAD_PACKET;
        landscape_settings_t options;
        memcpy(&options, body + CAPSULE_BYTES + KEY_BYTES, sizeof(options));
        if (!landscape_settings_valid(settings.scene, &options))
            return BAD_PACKET;
    }
    if (header.bytes[39]) {
        const unsigned target = studio_scene_object(settings.scene);
        const uint8_t *id = body + CAPSULE_BYTES;
        if (!target || (target == OBJECT_CRAB && header.bytes[39] != 2))
            return BAD_PACKET;
        if (!read_key(next[target], id, 's', true))
            return BAD_PACKET;
        if (next[target][0] && !file_exists(next[target]))
            return MISSING;
    }
    for (unsigned i = TARGET_FISH; i <= TARGET_OVERLAY; ++i) {
        const uint8_t *id = body + sizeof(settings) + (i - TARGET_FISH) * KEY_BYTES;
        if (!read_key(next[i], id, target_type(i), true))
            return BAD_PACKET;
        if (next[i][0] && !file_exists(next[i]))
            return MISSING;
    }
    next[TARGET_SHOW][0] = 0;
    if (!save_bindings(next))
        return IO_ERROR;
    if (header.bytes[39] == 1) {
        uint8_t landscape_packet[1 + sizeof(landscape_settings_t)] = {settings.scene};
        memcpy(landscape_packet + 1, body + CAPSULE_BYTES + KEY_BYTES, sizeof(landscape_settings_t));
        if (control_apply(CONTROL_LANDSCAPE, landscape_packet, sizeof(landscape_packet)) != ESP_OK)
            return BAD_PACKET;
    }
    uint8_t packet[2 + sizeof(settings)] = {0x9f, 0x0f};
    memcpy(packet + 2, &settings, sizeof(settings));
    return control_apply(CONTROL_SETTINGS, packet, sizeof(packet)) == ESP_OK ? OK : BAD_PACKET;
}

static bool read_sprite(FILE *file, aquarium_sprite_t *sprite)
{
    uint8_t packed[SPRITE_FRAME];
    if (fseek(file, HEADER, SEEK_SET) || fread(sprite->palette, 1, PALETTE, file) != PALETTE ||
        fread(packed, 1, sizeof(packed), file) != sizeof(packed))
        return false;
    uint8_t *pixels = &sprite->pixels[0][0];
    for (unsigned i = 0; i < SPRITE_FRAME; ++i) {
        pixels[i * 2] = packed[i] & 15;
        pixels[i * 2 + 1] = packed[i] >> 4;
    }
    return true;
}

static size_t object_request(const uint8_t *packet, size_t length, uint8_t *reply)
{
    if (length < 2 || !sprite_target(packet[1])) {
        reply[0] = BAD_PACKET;
        return 1;
    }
    const unsigned target = packet[1];
    aquarium_sprite_t sprite;
    const bool read = packet[0] == READ_OBJECT;
    if (length != (read ? 2 : 2 + sizeof(sprite))) {
        reply[0] = BAD_PACKET;
        return 1;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    esp_err_t result = ESP_OK;
    uint8_t status = OK;
    if (read) {
        bool loaded = false;
        if (mounted && bindings[target][0]) {
            FILE *file = open_item(bindings[target]);
            if (file) {
                item_header_t header;
                loaded = item_header(file, 's', &header) && read_sprite(file, &sprite);
                fclose(file);
            }
        }
        if (!loaded)
            result = control_object_read(target, &sprite);
        if (result == ESP_OK)
            memcpy(reply + 1, &sprite, sizeof(sprite));
    } else {
        memcpy(&sprite, packet + 2, sizeof(sprite));
        result = control_object_write(target, &sprite);
        if (result == ESP_OK && mounted && bindings[target][0]) {
            const uint8_t empty[KEY_BYTES] = {0};
            status = change_binding(target, empty);
        }
    }
    xSemaphoreGive(lock);
    if (result != ESP_OK)
        status = result == ESP_ERR_INVALID_ARG ? BAD_PACKET : IO_ERROR;
    reply[0] = status;
    return status == OK && read ? 1 + sizeof(sprite) : 1;
}

static size_t request_locked(const uint8_t *p, size_t len, uint8_t *reply)
{
    const unsigned op = p[0];
    key_t8 key;
    reply[0] = OK;
    if (op == INFO && (len == 1 || (len == 2 && p[1] == 1))) {
        uint64_t total = 0, free_bytes = 0;
        if (esp_vfs_fat_info(SD_ROOT, &total, &free_bytes) != ESP_OK) {
            reply[0] = IO_ERROR;
            return 1;
        }
        put32(reply + 1, total >> 20);
        put32(reply + 5, free_bytes >> 20);
        const unsigned count = len == 1 ? OBJECT_KITE : BINDINGS;
        for (unsigned i = 0; i < count; ++i) {
            uint8_t *dest = reply + 9 + i * KEY_BYTES + (i >= LEGACY_BINDINGS);
            memset(dest, 0, KEY_BYTES);
            if (bindings[i][0])
                memcpy(dest, bindings[i], KEY_BYTES);
        }
        reply[89] = show.running && show.count ? show.current + 1 : 0;
        return 90 + (count - LEGACY_BINDINGS) * KEY_BYTES;
    }
    if (op == LIST && len == 3)
        return list_items(read16(p + 1), reply);
    if (op == READ && len == 13 && read_key(key, p + 1, 0, false)) {
        FILE *file = open_item(key);
        if (!file) {
            reply[0] = MISSING;
            return 1;
        }
        const uint32_t offset = read32(p + 9);
        item_header_t head;
        const bool valid =
            item_header(file, key[0], &head) && offset <= head.size && !fseek(file, offset, SEEK_SET);
        const size_t count = valid ? fread(reply + 1, 1, STUDIO_CHUNK, file) : 0;
        if (!valid || ferror(file)) {
            reply[0] = IO_ERROR;
            fclose(file);
            return 1;
        }
        fclose(file);
        return 1 + count;
    }
    if (op == WRITE && len >= 22 && read_key(key, p + 1, 0, false)) {
        reply[0] = write_chunk(key, p + 9, len - 9);
    } else if (op == CANCEL_UPLOAD && len == 5) {
        if (upload.last && read32(p + 1) == upload.nonce) {
            char path[32];
            item_path(path, upload.key, "TMP");
            unlink(path);
            upload.last = 0;
        }
    } else if (op == DELETE && len == 9 && read_key(key, p + 1, 0, false)) {
        for (unsigned i = 0; i < BINDINGS; ++i) {
            if (!strcmp(bindings[i], key)) {
                reply[0] = BUSY;
                return 1;
            }
        }
        char path[32];
        item_path(path, key, "PFX");
        if (unlink(path))
            reply[0] = errno == ENOENT ? MISSING : IO_ERROR;
        if (reply[0] == OK) {
            item_path(path, key, "BAK");
            unlink(path);
        }
    } else if (op == BIND && len == 10) {
        reply[0] = change_binding(p[1], p + 2);
    } else if (op == THEME && len == 9 && read_key(key, p + 1, 't', false)) {
        reply[0] = apply_theme(key);
    } else if (op == CLOCK && len == 7) {
        const uint32_t unix_seconds = read32(p + 1);
        const int offset = (int16_t)read16(p + 5);
        if (unix_seconds < 1700000000U || offset < -840 || offset > 840) {
            reply[0] = BAD_PACKET;
            return 1;
        }
        if (timezone_minutes != offset) {
            FILE *file = fopen(LIB_DIR "/CLOCK.TZ", "wb");
            if (file) {
                fwrite(p + 5, 2, 1, file);
                fclose(file);
            }
            timezone_minutes = offset;
        }
        struct timeval tv = {.tv_sec = unix_seconds};
        if (settimeofday(&tv, NULL))
            reply[0] = IO_ERROR;
    } else {
        reply[0] = BAD_PACKET;
    }
    return 1;
}

size_t studio_request(const uint8_t *packet, size_t length, uint8_t reply[1 + STUDIO_CHUNK])
{
    if (!length || length > STUDIO_PACKET) {
        reply[0] = BAD_PACKET;
        return 1;
    }
    if (packet[0] == READ_OBJECT || packet[0] == WRITE_OBJECT)
        return object_request(packet, length, reply);
    if (!mounted) {
        reply[0] = NO_CARD;
        return 1;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    const size_t size = request_locked(packet, length, reply);
    xSemaphoreGive(lock);
    return size;
}

static bool supported_show_action(uint8_t action, uint8_t scene)
{
    switch (action) {
        case 0:
            return true;
        case 1:
        case 2:
            return scene == SCENE_AQUARIUM;
        case PLAY_METEOR:
            return scene == SCENE_SKY;
        case PLAY_FIREFLIES:
            return scene == SCENE_GRASS;
        case PLAY_SIGNAL:
            return scene == SCENE_CITY;
        case PLAY_LANTERN_GOLD:
        case PLAY_LANTERN_RED:
        case PLAY_LANTERN_PINK:
            return scene == SCENE_LANTERNS;
        case PLAY_FIREWORKS:
            return scene == SCENE_FIREWORKS;
        case PLAY_LANDSCAPE:
            return scene >= LANDSCAPE_FIRST && scene < LANDSCAPE_END;
        default:
            return false;
    }
}

static void load_show(const char *key)
{
    show = (show_t){.day = -1};
    strcpy(show.key, key);
    if (!key[0])
        return;
    FILE *file = open_item(key);
    if (!file)
        return;
    item_header_t head;
    uint8_t minutes[2];
    bool valid = item_header(file, 'p', &head) && fread(minutes, sizeof(minutes), 1, file) == 1 &&
                 fread(show.bytes, SHOW_LINE, head.frames, file) == head.frames;
    fclose(file);
    if (!valid)
        return;
    show.at = read16(minutes);
    if (show.at != UINT16_MAX && show.at >= 24 * 60)
        return;
    for (unsigned i = 0; i < head.frames; ++i) {
        const uint8_t *step = show.bytes[i];
        aquarium_settings_t settings;
        memcpy(&settings, step + 3, sizeof(settings));
        key_t8 item;
        if (!control_settings_valid(&settings) || read16(step) < 1 || read16(step) > 3600 ||
            !supported_show_action(step[2], settings.scene) ||
            !read_key(item, step + 3 + sizeof(settings), 'a', settings.scene != SCENE_CUSTOM))
            return;
    }
    show.count = head.frames;
}

static void show_action(uint8_t action, const aquarium_settings_t *settings)
{
    if (!action)
        return;
    if (action == 1)
        aquarium_feed(60, 32);
    else if (action == 2)
        aquarium_bubble_burst();
    else if (action == PLAY_LANDSCAPE) {
        const uint8_t args[] = {action, settings->scene, settings->scene == SCENE_TRAIN ? 2 : 0, 60, 48};
        aquarium_play(args, sizeof(args));
    } else {
        const uint8_t args[] = {action, action == PLAY_SIGNAL ? 1 : 60, action == PLAY_FIREWORKS ? 37 : 73};
        aquarium_play(args, action == PLAY_SIGNAL ? 2 : 3);
    }
}

static void advance_show(aquarium_settings_t *settings, key_t8 custom, int64_t now)
{
    if (strcmp(show.key, bindings[TARGET_SHOW]))
        load_show(bindings[TARGET_SHOW]);
    if (!show.count)
        return;
    bool changed = false;
    if (!show.running) {
        const int64_t civil = (int64_t)time(NULL) + timezone_minutes * 60;
        const int64_t today = civil / 86400;
        if (show.at != UINT16_MAX &&
            (civil < 1700000000 || (civil % 86400) / 60 != show.at || show.day == today))
            return;
        show.day = today;
        show.running = true;
        show.current = 0;
        changed = true;
    } else if (now - show.since >= (int64_t)read16(show.bytes[show.current]) * 1000000) {
        if (++show.current == show.count) {
            show.current = 0;
            if (show.at != UINT16_MAX) {
                show.running = false;
                return;
            }
        }
        changed = true;
    }
    const uint8_t *step = show.bytes[show.current];
    aquarium_settings_t next;
    memcpy(&next, step + 3, sizeof(next));
    next.rotate = settings->rotate;
    next.mirror = settings->mirror;
    *settings = next;
    if (settings->scene == SCENE_CUSTOM)
        memcpy(custom, step + 3 + sizeof(next), KEY_BYTES);
    if (changed) {
        show.since = now;
        if (settings->scene == SCENE_CUSTOM)
            tracks[TARGET_CUSTOM].key[0] = 0;
        show_action(step[2], settings);
    }
}

static uint16_t rgb565(const uint8_t *rgb)
{
    return (rgb[0] >> 3) << 11 | (rgb[1] >> 2) << 5 | rgb[2] >> 3;
}

static bool update_track(unsigned target, const char *key, int64_t now)
{
    track_t *track = &tracks[target];
    const bool sprite = sprite_target(target);
    const bool changed = track->start == -1 || strcmp(track->key, key) != 0;
    if (changed) {
        *track = (track_t){.start = now};
        strcpy(track->key, key);
    }
    if (!key[0])
        return changed;
    unsigned frame = 0;
    if (!changed && track->valid) {
        if (sprite)
            return false;
        frame = ((now - track->start) * track->head.fps / 1000000) % track->head.frames;
        if (frame == track->frame)
            return false;
    }
    FILE *file = open_item(key);
    if (!file) {
        const bool had_frame = track->valid;
        track->valid = false;
        return changed || had_frame;
    }
    uint8_t palette[PALETTE];
    const bool load_header = changed || !track->valid;
    bool valid = !load_header || item_header(file, key[0], &track->head);
    if (valid && sprite) {
        aquarium_sprite_t *image =
            target >= TARGET_NEW_SPRITE ? &landscape_sprite : &drawn_sprites[target - TARGET_FISH];
        valid = read_sprite(file, image);
    } else if (valid) {
        valid = (!load_header || fread(palette, 1, PALETTE, file) == PALETTE) &&
                !fseek(file, HEADER + PALETTE + frame * CANVAS_FRAME, SEEK_SET) &&
                fread(canvas, 1, CANVAS_FRAME, file) == CANVAS_FRAME;
        if (valid && load_header) {
            for (unsigned i = 0; i < 16; ++i)
                canvas_palette[i] = rgb565(palette + i * 3);
        }
    }
    fclose(file);
    const bool dirty = changed || valid || track->valid;
    track->frame = frame;
    track->valid = valid;
    return dirty;
}

static void apply_scene_sprite(uint8_t scene, unsigned target, bool from_card)
{
    aquarium_sprite_t stored;
    const aquarium_sprite_t *sprite = NULL;
    if (from_card) {
        sprite = target == TARGET_CRAB ? &drawn_sprites[TARGET_CRAB - TARGET_FISH] : &landscape_sprite;
    } else if (control_object_read(target, &stored) == ESP_OK) {
        sprite = &stored;
    }
    if (target == TARGET_CRAB)
        aquarium_set_crab_sprite(sprite);
    else if (scene >= LANDSCAPE_FIRST)
        landscape_set_sprite(scene, sprite);
    else
        aquarium_set_scene_sprite(scene, sprite);
}

void studio_frame(aquarium_settings_t *settings, const aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS],
                  bool sprites_changed)
{
    static aquarium_settings_t current_show;
    static bool show_override;
    static unsigned previous_sprite;
    static bool refresh_object;
    refresh_object |= sprites_changed;
    if (!mounted) {
        if (settings->scene == SCENE_CUSTOM)
            settings->scene = SCENE_AQUARIUM;
        if (sprites_changed)
            aquarium_set_sprites(sprites);
        const unsigned target = studio_scene_object(settings->scene);
        if (target && (target != previous_sprite || refresh_object)) {
            apply_scene_sprite(settings->scene, target, false);
        }
        previous_sprite = target;
        refresh_object = false;
        return;
    }
    bool dirty = sprites_changed;
    if (xSemaphoreTake(lock, 0) == pdTRUE) {
        const int64_t now = esp_timer_get_time();
        key_t8 custom;
        memcpy(custom, bindings[TARGET_CUSTOM], sizeof(custom));
        advance_show(settings, custom, now);
        show_override = show.running;
        current_show = *settings;
        const unsigned target = settings->scene == SCENE_CUSTOM ? TARGET_CUSTOM : TARGET_OVERLAY;
        const unsigned inactive = target == TARGET_CUSTOM ? TARGET_OVERLAY : TARGET_CUSTOM;
        tracks[inactive].key[0] = 0;
        tracks[inactive].valid = false;
        update_track(target, target == TARGET_CUSTOM ? custom : bindings[TARGET_OVERLAY], now);
        canvas_valid = tracks[target].valid;
        for (unsigned i = TARGET_FISH; i <= OBJECT_FISH_LAST; ++i) {
            dirty |= update_track(i, bindings[i], now);
        }
        const unsigned i = studio_scene_object(settings->scene);
        if (i) {
            if (previous_sprite != i)
                tracks[i].start = -1;
            if (update_track(i, bindings[i], now) || refresh_object) {
                apply_scene_sprite(settings->scene, i, tracks[i].valid);
            }
        }
        previous_sprite = i;
        refresh_object = false;
        xSemaphoreGive(lock);
    } else if (show_override) {
        *settings = current_show;
    }
    if (dirty) {
        static aquarium_sprite_t live[AQUARIUM_ASSET_SLOTS];
        for (unsigned i = 0; i < AQUARIUM_ASSET_SLOTS; ++i) {
            live[i] = tracks[TARGET_FISH + i].valid ? drawn_sprites[i] : sprites[i];
        }
        aquarium_set_sprites(live);
    }
    if (settings->scene == SCENE_AQUARIUM && tracks[TARGET_FISH + AQUARIUM_PLANT_SLOT].valid) {
        settings->plants = AQUARIUM_CUSTOM_PLANTS;
    }
}

void studio_paint(aquarium_row_t *frame, uint8_t scene)
{
    if (!canvas_valid || (scene == SCENE_CUSTOM && !tracks[TARGET_CUSTOM].valid) ||
        (scene != SCENE_CUSTOM && !tracks[TARGET_OVERLAY].valid))
        return;
    for (unsigned y = 0; y < CANVAS_SIDE; ++y) {
        for (unsigned x = 0; x < CANVAS_SIDE; ++x) {
            const uint8_t packed = canvas[y * (CANVAS_SIDE / 2) + x / 2];
            const unsigned ink = ((x & 1) ? packed >> 4 : packed) & 15;
            if (!ink)
                continue;
            const uint16_t color = canvas_palette[ink];
            frame[y * 2][x * 2] = frame[y * 2][x * 2 + 1] = color;
            frame[y * 2 + 1][x * 2] = frame[y * 2 + 1][x * 2 + 1] = color;
        }
    }
}
