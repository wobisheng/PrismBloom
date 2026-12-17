#include "community.h"
#include "pixel_draw.h"

#include <stdatomic.h>
#include <string.h>

#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

enum { UNIT = 16 };

typedef struct {
    uint32_t id;
    int x, y, vx, vy, heading, pace, width, target_y;
    unsigned phase, decision, life;
} swimmer_t;

static community_fish_t school[COMMUNITY_LIMIT];
static swimmer_t swimmers[COMMUNITY_LIMIT];
static unsigned tick;
static uint32_t random_state;
static atomic_uint count;
static atomic_bool active;
static atomic_uint packed_options = 12 | COMMUNITY_LIMIT << 8;
static StaticSemaphore_t storage;
static SemaphoreHandle_t lock;

community_options_t community_options(void)
{
    const unsigned value = atomic_load(&packed_options);
    return (community_options_t){value & 255, (value >> 8) & 255, (value >> 16) & 255};
}

void community_set_options(community_options_t options)
{
    atomic_store(&packed_options,
                 options.visible | (unsigned)options.fetch << 8 | (unsigned)options.plants << 16);
}

void community_set_active(bool enabled)
{
    atomic_store(&active, enabled);
}

bool community_active(void)
{
    return atomic_load(&active);
}

unsigned community_count(void)
{
    return atomic_load(&count);
}

bool community_lookup(uint32_t id, uint32_t source, community_fish_t *out)
{
    if (!community_count())
        return false;
    xSemaphoreTake(lock, portMAX_DELAY);
    bool found = false;
    const unsigned total = community_count();
    for (unsigned i = 0; i < total; ++i) {
        if (school[i].id == id && school[i].source == source) {
            *out = school[i];
            found = true;
            break;
        }
    }
    xSemaphoreGive(lock);
    return found;
}

void community_add(const community_fish_t *fish)
{
    if (!lock)
        lock = xSemaphoreCreateMutexStatic(&storage);
    xSemaphoreTake(lock, portMAX_DELAY);
    const unsigned total = community_count();
    unsigned index = 0;
    while (index < total && school[index].id != fish->id)
        ++index;
    if (index < COMMUNITY_LIMIT) {
        school[index] = *fish;
        if (index == total)
            atomic_store(&count, total + 1);
    }
    xSemaphoreGive(lock);
}

void community_publish(const community_fish_t *records, unsigned total)
{
    if (total > COMMUNITY_LIMIT)
        return;
    if (!lock)
        lock = xSemaphoreCreateMutexStatic(&storage);
    xSemaphoreTake(lock, portMAX_DELAY);
    memcpy(school, records, total * sizeof(*school));
    atomic_store(&count, total);
    xSemaphoreGive(lock);
}

unsigned community_keep_cached(community_fish_t *records, unsigned total, unsigned target)
{
    if (!community_count())
        return total;
    xSemaphoreTake(lock, portMAX_DELAY);
    const unsigned cached = community_count();
    for (unsigned i = 0; i < cached && total < target; ++i) {
        unsigned j = 0;
        while (j < total && records[j].id != school[i].id)
            ++j;
        if (j == total)
            records[total++] = school[i];
    }
    xSemaphoreGive(lock);
    return total;
}

static const community_fish_t *fish_by_id(uint32_t id, unsigned total)
{
    for (unsigned i = 0; i < total; ++i) {
        if (school[i].id == id)
            return &school[i];
    }
    return NULL;
}

static void draw_swimmer(aquarium_row_t *frame, const swimmer_t *swimmer, const community_fish_t *fish)
{
    const int width = swimmer->width;
    const int height = width * AQUARIUM_SPRITE_HEIGHT / AQUARIUM_SPRITE_WIDTH;
    const int left = swimmer->x / UNIT - width / 2;
    const int top = swimmer->y / UNIT - height / 2 + wave(tick + swimmer->phase) / 16;
    const bool facing_right = swimmer->vx ? swimmer->vx > 0 : swimmer->heading > 0;
    for (int dy = 0; dy < height; ++dy) {
        const int row = dy * AQUARIUM_SPRITE_HEIGHT / height;
        for (int dx = 0; dx < width; ++dx) {
            const int column = (facing_right ? dx : width - 1 - dx) * AQUARIUM_SPRITE_WIDTH / width;
            const uint8_t packed = fish->pixels[(row * AQUARIUM_SPRITE_WIDTH + column) / 2];
            const unsigned ink = ((column & 1) ? packed >> 4 : packed) & 15;
            if (ink)
                put(frame, left + dx, top + dy, fish->palette[ink]);
        }
    }
}

static unsigned random_below(unsigned limit)
{
    if (!random_state)
        random_state = esp_random() | 1;
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state % limit;
}

static const community_fish_t *choose_fish(unsigned slot, unsigned visible, unsigned total)
{
    const community_fish_t *choice = NULL;
    unsigned candidates = 0;
    for (unsigned i = 0; i < total; ++i) {
        bool swimming = false;
        for (unsigned j = 0; j < visible; ++j) {
            if (school[i].id == swimmers[j].id) {
                swimming = true;
                break;
            }
        }
        if (!swimming && random_below(++candidates) == 0)
            choice = &school[i];
    }
    return choice ? choice : fish_by_id(swimmers[slot].id, total);
}

static void advance_swimmer(swimmer_t *fish)
{
    if (fish->life && --fish->life) {
        if (fish->decision && --fish->decision == 0) {
            fish->decision = 30 + random_below(86);
            fish->target_y = (13 + (int)random_below(94)) * UNIT;
            fish->pace = random_below(5) == 0 ? 2 : 6 + random_below(22);
            if (random_below(3) == 0)
                fish->heading = -fish->heading;
        }
        const int margin = fish->width / 2 + 5;
        if (fish->x < margin * UNIT)
            fish->heading = 1;
        if (fish->x > (AQUARIUM_WIDTH - margin) * UNIT)
            fish->heading = -1;
    }
    const int target_vx = fish->heading * (fish->life ? fish->pace : 26);
    const int target_vy = max_int(-11, min_int(11, (fish->target_y - fish->y) / 10));
    fish->vx += max_int(-2, min_int(2, target_vx - fish->vx));
    fish->vy += max_int(-1, min_int(1, target_vy - fish->vy));
    fish->x += fish->vx;
    fish->y += fish->vy;
}

void community_draw(aquarium_row_t *frame, unsigned desired)
{
    if (!community_count())
        return;
    xSemaphoreTake(lock, portMAX_DELAY);
    const unsigned total = community_count();
    const unsigned visible = min_int(min_int(COMMUNITY_LIMIT, desired), total);
    for (unsigned i = visible; i < COMMUNITY_LIMIT; ++i)
        swimmers[i].id = 0;
    for (unsigned i = 0; i < visible; ++i) {
        swimmer_t *swimmer = &swimmers[i];
        const community_fish_t *fish = fish_by_id(swimmer->id, total);
        const int half_width = swimmer->width / 2;
        const bool outside = !swimmer->life && (swimmer->x / UNIT <= half_width - swimmer->width ||
                                                swimmer->x / UNIT >= AQUARIUM_WIDTH + half_width);
        if (!fish || outside) {
            const bool entering = fish == NULL;
            fish = choose_fish(i, visible, total);
            if (!fish)
                continue;
            const int direction = random_below(2) ? 1 : -1;
            const int width = visible > AQUARIUM_MAX_FISH ? 10 + random_below(9) : 16 + random_below(12);
            const int start = entering        ? 13 + (int)random_below(94)
                              : direction > 0 ? 3 - (width - width / 2)
                                              : AQUARIUM_WIDTH + width / 2 - 3;
            const int y = (13 + (int)random_below(94)) * UNIT;
            const int pace = 8 + random_below(17);
            *swimmer = (swimmer_t){
                .id = fish->id,
                .heading = direction,
                .width = width,
                .pace = pace,
                .vx = direction * pace,
                .x = start * UNIT,
                .y = y,
                .target_y = y,
                .phase = random_below(64),
                .decision = 16 + random_below(76),
                .life = 130 + random_below(241),
            };
        }
        draw_swimmer(frame, swimmer, fish);
        advance_swimmer(swimmer);
    }
    ++tick;
    xSemaphoreGive(lock);
}
