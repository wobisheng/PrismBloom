#include "aquarium.h"
#include "community.h"
#include "landscapes.h"
#include "pixel_draw.h"

#include <stdlib.h>
#include <string.h>

enum { FP = 16, FOOD_COUNT = 7, BUBBLE_COUNT = 20 };
enum { MIN_FISH_DEPTH = 0, MAX_FISH_DEPTH = 2, HUNT_FRAMES = 96 };
enum {
    ROUTE_STEP_FRAMES = 5,
    ROUTE_REJOIN_FRAMES = 16,
    CITY_CARS = 4,
    CITY_ROAD_LENGTH = 130,
    CITY_STOP = 97,
    PLAYER_LANTERNS = 8
};

typedef struct {
    uint16_t shade, mid, light;
} plant_colors_t;
static const plant_colors_t plant_colors[] = {
    {RGB(12, 72, 57), RGB(26, 163, 109), RGB(115, 245, 157)},
    {RGB(46, 28, 98), RGB(123, 69, 195), RGB(224, 152, 250)},
    {RGB(23, 58, 95), RGB(34, 124, 232), RGB(104, 221, 255)},
};

typedef struct {
    uint16_t rim, body, shade, stripe;
} fish_colors_t;
static const fish_colors_t fish_colors[] = {
    {RGB(255, 218, 147), RGB(246, 147, 63), RGB(103, 53, 114), RGB(255, 242, 184)},
    {RGB(139, 255, 222), RGB(50, 201, 188), RGB(32, 80, 146), RGB(214, 255, 238)},
    {RGB(255, 172, 224), RGB(223, 91, 166), RGB(107, 53, 151), RGB(255, 220, 248)},
};

typedef struct {
    int x, y;
    int8_t direction;
    uint8_t depth, speed, phase, color;
} fish_t;
typedef struct {
    int x, y;
    bool active;
} pellet_t;
typedef struct {
    uint8_t x, start_y, speed, radius;
} bubble_t;
typedef struct {
    aquarium_sprite_t image;
    uint16_t colors[AQUARIUM_PALETTE];
    uint8_t x, y, width, height;
} custom_sprite_t;

static aquarium_row_t framebuffer[AQUARIUM_HEIGHT];
static aquarium_row_t cycle_framebuffer[AQUARIUM_HEIGHT];
static aquarium_row_t *pixels = framebuffer;
static fish_t fish[AQUARIUM_MAX_FISH];
static pellet_t pellets[FOOD_COUNT];
static bubble_t bubbles[BUBBLE_COUNT];
static custom_sprite_t custom[AQUARIUM_SLOTS], custom_plant, custom_bird, custom_sign, custom_crab;
static custom_sprite_t custom_kite, custom_lantern, custom_firework;
static void draw_sprite(const custom_sprite_t *sprite, int x, int y, int size, bool flip);
static void draw_sprite_blend(const custom_sprite_t *sprite, int x, int y, int size, bool flip,
                              unsigned opacity);
static unsigned custom_count;
static uint32_t random_state, clock_tick;
enum { FIREWORKS_SHELLS = 26, FIREWORKS_TAPS = 6, FIREWORKS_BURST_TICKS = 30, FIREWORKS_PRISM_TINT = 128 };
typedef struct {
    uint8_t x, y, launch_x, rise, age, delay, size, kind;
    uint16_t color, seed;
} firework_shell_t;
static struct {
    firework_shell_t shells[FIREWORKS_SHELLS];
    point_t taps[FIREWORKS_TAPS];
    unsigned count, sequence, cooldown;
    uint8_t interval;
    bool active;
} fireworks;
static unsigned feed_left, burst_age;
static uint8_t respawn_ticks[AQUARIUM_MAX_FISH], hidden_ticks[AQUARIUM_MAX_FISH];
static struct {
    int hunter, prey, searcher;
    unsigned frames, pause, bubbles, searching;
    point_t bite, cover, search;
} hunt;
static struct {
    point_t toy, meteor, fireflies;
    unsigned toy_time, meteor_time, firefly_time, wind_time, wind, rotor, kite_time;
    uint8_t route[2 * PLAY_ROUTE_POINTS];
    unsigned route_count, route_time, route_bird;
    int traffic[CITY_CARS];
    bool red_signal;
    struct {
        uint8_t x, y, color;
        unsigned age;
        bool active;
    } lanterns[PLAYER_LANTERNS];
    unsigned next_lantern;
} play;

static unsigned random_below(unsigned limit)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state % limit;
}

static void light(int x, int y, uint16_t color, unsigned strength)
{
    if ((unsigned)x < AQUARIUM_WIDTH && (unsigned)y < AQUARIUM_HEIGHT) {
        pixels[y][x] = blend(pixels[y][x], color, strength);
    }
}

void aquarium_init(uint32_t seed)
{
    random_state = seed ? seed : 0x62a71e51;
    clock_tick = 0;
    memset(&fireworks, 0, sizeof(fireworks));
    feed_left = burst_age = custom_count = 0;
    memset(pellets, 0, sizeof(pellets));
    memset(respawn_ticks, 0, sizeof(respawn_ticks));
    memset(hidden_ticks, 0, sizeof(hidden_ticks));
    memset(&hunt, 0, sizeof(hunt));
    hunt.hunter = hunt.prey = hunt.searcher = -1;
    hunt.pause = 36;
    memset(&play, 0, sizeof(play));
    for (unsigned i = 0; i < CITY_CARS; ++i)
        play.traffic[i] = i * 36 % CITY_ROAD_LENGTH * FP;
    for (unsigned i = 0; i < AQUARIUM_MAX_FISH; ++i) {
        fish[i] = (fish_t){
            .x = (15 + (i * 43) % 93) * FP,
            .y = (27 + i % 3 * 20 + random_below(15)) * FP,
            .direction = (i / 2) % 2 == 0 ? 1 : -1,
            .depth = i % 3,
            .speed = 5 + i % 3 * 2 + random_below(5),
            .phase = random_below(64),
            .color = (i / 3 + i) % 3,
        };
    }
    for (unsigned i = 0; i < BUBBLE_COUNT; ++i) {
        bubbles[i] = (bubble_t){
            .x = i % 2 == 0 ? 10 + random_below(21) : 89 + random_below(17),
            .start_y = random_below(80),
            .speed = 2 + random_below(4),
            .radius = 1 + random_below(3),
        };
    }
}

static bool load_sprite(custom_sprite_t *entry, const aquarium_sprite_t *image)
{
    int left = AQUARIUM_SPRITE_WIDTH, right = -1, top = AQUARIUM_SPRITE_HEIGHT, bottom = -1;
    for (int y = 0; y < AQUARIUM_SPRITE_HEIGHT; ++y) {
        for (int x = 0; x < AQUARIUM_SPRITE_WIDTH; ++x) {
            if (image->pixels[y][x] != 0) {
                left = min_int(left, x);
                right = max_int(right, x);
                top = min_int(top, y);
                bottom = max_int(bottom, y);
            }
        }
    }
    if (right < 0) {
        entry->width = 0;
        return false;
    }
    entry->image = *image;
    entry->x = left;
    entry->y = top;
    entry->width = right - left + 1;
    entry->height = bottom - top + 1;
    for (unsigned color = 1; color < AQUARIUM_PALETTE; ++color) {
        const uint8_t *rgb = image->palette[color];
        entry->colors[color] = RGB(rgb[0], rgb[1], rgb[2]);
    }
    return true;
}

void aquarium_set_sprites(const aquarium_sprite_t sprites[AQUARIUM_ASSET_SLOTS])
{
    custom_count = 0;
    for (unsigned i = 0; i < AQUARIUM_SLOTS; ++i) {
        if (load_sprite(&custom[custom_count], &sprites[i]))
            ++custom_count;
    }
    load_sprite(&custom_plant, &sprites[AQUARIUM_PLANT_SLOT]);
    load_sprite(&custom_bird, &sprites[AQUARIUM_BIRD_SLOT]);
    load_sprite(&custom_sign, &sprites[AQUARIUM_SIGN_SLOT]);
}

void aquarium_set_crab_sprite(const aquarium_sprite_t *sprite)
{
    if (sprite)
        load_sprite(&custom_crab, sprite);
    else
        custom_crab.width = 0;
}

void aquarium_set_scene_sprite(uint8_t scene, const aquarium_sprite_t *sprite)
{
    custom_sprite_t *target = scene == SCENE_GRASS      ? &custom_kite
                              : scene == SCENE_LANTERNS ? &custom_lantern
                                                        : &custom_firework;
    if (sprite)
        load_sprite(target, sprite);
    else
        target->width = 0;
}

void aquarium_feed(int x, int y)
{
    for (unsigned i = 0; i < FOOD_COUNT; ++i) {
        const int px = max_int(2, min_int(AQUARIUM_WIDTH - 3, x + (int)i * 4 - 12 + (int)random_below(5)));
        const int py = max_int(5, min_int(93, y + (int)random_below(7) - 3));
        pellets[i] = (pellet_t){.x = px * FP, .y = py * FP, .active = true};
    }
    feed_left = 156;
}

void aquarium_bubble_burst(void)
{
    burst_age = 1;
}

void aquarium_play(const uint8_t *packet, size_t length)
{
    if (!length)
        return;
    switch (packet[0]) {
        case PLAY_TOY:
            play.toy = (point_t){packet[1], max_int(8, min_int(91, packet[2]))};
            play.toy_time = 180;
            break;
        case PLAY_ROUTE:
            play.route_count = (length - 2) / 2;
            play.route_bird = packet[1];
            memcpy(play.route, packet + 2, length - 2);
            play.route_time = 0;
            break;
        case PLAY_METEOR:
            play.meteor = (point_t){min_int(99, packet[1]), min_int(67, packet[2])};
            play.meteor_time = 28;
            break;
        case PLAY_WIND:
            play.wind_time = packet[1] ? 96 : 0;
            if (packet[1])
                play.kite_time = 180;
            break;
        case PLAY_FIREFLIES:
            play.fireflies = (point_t){packet[1], max_int(72, min_int(102, packet[2]))};
            play.firefly_time = 120;
            break;
        case PLAY_SIGNAL:
            play.red_signal = packet[1] != 0;
            break;
        case PLAY_LANTERN_GOLD:
        case PLAY_LANTERN_RED:
        case PLAY_LANTERN_PINK: {
            const unsigned i = play.next_lantern++ % PLAYER_LANTERNS;
            play.lanterns[i].x = packet[1];
            play.lanterns[i].y = max_int(12, min_int(90, packet[2]));
            play.lanterns[i].color = packet[0] - PLAY_LANTERN_GOLD;
            play.lanterns[i].age = 0;
            play.lanterns[i].active = true;
            break;
        }
        case PLAY_FIREWORKS:
            if (length == 3 && fireworks.count < FIREWORKS_TAPS) {
                fireworks.taps[fireworks.count++] = (point_t){packet[1], packet[2]};
            }
            break;
        case PLAY_LANDSCAPE:
            if (landscape_packet_valid(packet, length))
                landscape_play(packet);
            break;
    }
}

static unsigned fireworks_hash(unsigned value)
{
    value ^= value >> 8;
    value *= 0x45d9f3b;
    return value ^ (value >> 16);
}

static void launch_firework(point_t point, const fireworks_settings_t *settings, unsigned delay, bool manual)
{
    static const uint16_t colors[] = {RGB(255, 169, 65), RGB(255, 90, 148), RGB(100, 189, 255),
                                      RGB(108, 255, 172), RGB(208, 142, 255)};
    firework_shell_t *slot = NULL;
    firework_shell_t *oldest = &fireworks.shells[0];
    for (unsigned i = 0; i < FIREWORKS_SHELLS; ++i) {
        firework_shell_t *shell = &fireworks.shells[i];
        if (!shell->rise) {
            slot = shell;
            break;
        }
        if (shell->age > oldest->age)
            oldest = shell;
    }
    if (!slot) {
        if (!manual)
            return;
        slot = oldest;
    }
    const unsigned seed = fireworks_hash(++fireworks.sequence + clock_tick * 137) & 0xFFFF;
    const int y = max_int(0, min_int(FIREWORKS_SKY_BOTTOM - 1, point.y));
    const int x = max_int(0, min_int(AQUARIUM_WIDTH - 1, point.x));
    const unsigned palette = settings->palette && settings->palette < FIREWORKS_CUSTOM_COLOR
                                 ? settings->palette - 1
                                 : (fireworks.sequence - 1) % (sizeof(colors) / sizeof(*colors));
    const unsigned kind = settings->kind ? settings->kind : 1 + (seed >> 5) % FIREWORKS_PRISM;
    const bool rainbow =
        settings->palette == FIREWORKS_PRISM_COLOR || (kind == FIREWORKS_PRISM && settings->palette == 0);
    *slot = (firework_shell_t){
        .x = x,
        .y = y,
        .launch_x = max_int(2, min_int(117, x + (int)(seed % 25) - 12)),
        .rise = 7 + (99 - y) / 9,
        .delay = delay,
        .size = settings->size,
        .kind = kind | (rainbow ? FIREWORKS_PRISM_TINT : 0),
        .color = settings->palette == FIREWORKS_CUSTOM_COLOR
                     ? RGB(settings->red, settings->green, settings->blue)
                     : colors[palette],
        .seed = seed,
    };
}

void fireworks_step(const fireworks_settings_t *settings, bool active)
{
    if (!active) {
        if (fireworks.active)
            memset(fireworks.shells, 0, sizeof(fireworks.shells));
        fireworks.active = false;
        fireworks.count = 0;
        return;
    }
    for (unsigned i = 0; i < FIREWORKS_SHELLS; ++i) {
        firework_shell_t *shell = &fireworks.shells[i];
        if (!shell->rise)
            continue;
        if (shell->delay)
            --shell->delay;
        else if (++shell->age >= shell->rise + FIREWORKS_BURST_TICKS)
            shell->rise = 0;
    }
    for (unsigned i = 0; i < fireworks.count; ++i) {
        launch_firework(fireworks.taps[i], settings, 0, true);
    }
    fireworks.count = 0;
    if (!fireworks.active || fireworks.interval != settings->interval) {
        fireworks.interval = settings->interval;
        fireworks.cooldown = 0;
    }
    fireworks.active = true;
    if (!settings->interval)
        return;
    if (fireworks.cooldown) {
        --fireworks.cooldown;
        return;
    }
    fireworks.cooldown = settings->interval * AQUARIUM_FRAME_RATE - 1;
    const unsigned seed = fireworks_hash(clock_tick + fireworks.sequence * 439);
    for (unsigned i = 0; i < settings->count; ++i) {
        const unsigned varied = fireworks_hash(seed + i * 137);
        const int x = (int)((2 * i + 1) * AQUARIUM_WIDTH / (2 * settings->count)) + (int)(varied % 19) - 9;
        const int y = 16 + (int)((varied >> 7) % 46);
        launch_firework((point_t){x, y}, settings, i * 3, false);
    }
}

static point_t rocket_position(const firework_shell_t *shell, int age)
{
    const int rise = shell->rise;
    const int progress = age * (2 * rise - age);
    return (point_t){
        shell->launch_x + (shell->x - shell->launch_x) * progress / (rise * rise),
        96 + (shell->y - 96) * progress / (rise * rise),
    };
}

static point_t firework_spark(const firework_shell_t *shell, unsigned ray, int age, int rays)
{
    const unsigned noise = fireworks_hash(shell->seed + ray * 71);
    const unsigned angle = shell->seed + ray * 64 / rays;
    int dx = wave(angle + 16), dy = wave(angle);
    int radius = ((8 + shell->size * 6) * age * (58 - age)) / 841;
    int fall = age * age / 104;
    switch (shell->kind & ~FIREWORKS_PRISM_TINT) {
        case FIREWORKS_CHRYSANTHEMUM:
            radius = radius * (18 + (noise & 7)) / 23;
            break;
        case FIREWORKS_RING:
            fall /= 2;
            break;
        case FIREWORKS_WILLOW:
            radius = radius * (16 + (noise & 7)) / 22;
            fall = age * age / 34;
            break;
        case FIREWORKS_PEONY:
            if (ray & 1)
                radius = radius * 9 / 16;
            break;
        case FIREWORKS_PRISM:
            radius = radius * (18 + (noise & 7) + (ray % 3 == 0 ? 2 : 0)) / 23;
            fall = age * age / (56 + ray % 4 * 19);
            break;
        case FIREWORKS_HEART: {
            const unsigned p = ray * 64 / rays;
            const int s = wave(p);
            dx = s * s * s / 1024;
            dy = (-13 * wave(p + 16) + 5 * wave(2 * p + 16) + 2 * wave(3 * p + 16) + wave(4 * p + 16)) / 17;
            break;
        }
    }
    return (point_t){shell->x + dx * radius / 32, shell->y + dy * radius / 32 + fall};
}

static void draw_firework(const firework_shell_t *shell)
{
    static const uint16_t spectrum[] = {RGB(255, 116, 94), RGB(255, 212, 85),  RGB(131, 244, 139),
                                        RGB(76, 222, 247), RGB(132, 163, 255), RGB(241, 130, 244)};
    const uint16_t gold_white = RGB(255, 239, 189);
    const uint16_t pale = blend(shell->color, gold_white, 7);
    const unsigned kind = shell->kind & ~FIREWORKS_PRISM_TINT;
    const bool rainbow = shell->kind & FIREWORKS_PRISM_TINT;
    if (shell->age < shell->rise) {
        const point_t head = rocket_position(shell, shell->age);
        const point_t tail = rocket_position(shell, max_int(0, shell->age - 3));
        line(pixels, tail, head, blend(0, shell->color, 6));
        light(head.x - 1, head.y, shell->color, 6);
        light(head.x + 1, head.y, shell->color, 6);
        put(pixels, head.x, head.y, pale);
        return;
    }

    const int age = shell->age - shell->rise;
    if (custom_firework.width && age < FIREWORKS_BURST_TICKS - 4) {
        const int radius = ((8 + shell->size * 6) * (age + 2) * (56 - age)) / 841;
        const unsigned fade = 16 - max_int(0, age - 12) * 4 / 5;
        draw_sprite_blend(&custom_firework, shell->x, shell->y, max_int(2, min_int(44, 2 * radius)), false,
                          fade);
        return;
    }
    if (custom_firework.width)
        return;
    if (age < 4) {
        const int radius = 1 + age;
        ellipse(pixels, shell->x, shell->y, radius, radius, blend(0, shell->color, 10 - age));
        put(pixels, shell->x, shell->y, pale);
        light(shell->x + radius + 1, shell->y, pale, 8);
        light(shell->x, shell->y - radius - 1, pale, 8);
    }
    const int rays = kind == FIREWORKS_PRISM ? 40 : kind == FIREWORKS_PEONY ? 36 : 28;
    for (int i = 0; i < rays; ++i) {
        const unsigned seed = fireworks_hash(shell->seed + i * 71);
        if (age >= 20 && (seed & 3) < (unsigned)(age - 20) / 3)
            continue;
        const point_t tip = firework_spark(shell, i, age, rays);
        const int fade = 16 - max_int(0, age - 12) * 4 / 5;
        const unsigned band = (i / 2 + shell->seed) % 6;
        const uint16_t ink = rainbow                                ? spectrum[band]
                             : (kind == FIREWORKS_PEONY && (i & 1)) ? pale
                                                                    : shell->color;
        if (kind != FIREWORKS_RING && kind != FIREWORKS_HEART) {
            const int trail = kind == FIREWORKS_WILLOW || kind == FIREWORKS_PRISM ? 9 : 6;
            const point_t tail = firework_spark(shell, i, max_int(0, age - trail), rays);
            const point_t near_tip = firework_spark(shell, i, max_int(0, age - 2), rays);
            line(pixels, tail, tip, blend(0, ink, fade * 2 / 5));
            line(pixels, near_tip, tip, blend(0, ink, fade * 2 / 3));
        }
        const uint16_t highlight = (seed + clock_tick) % 5 == 0 ? blend(ink, gold_white, 8) : ink;
        light(tip.x, tip.y, highlight, fade);
        if (kind == FIREWORKS_PRISM && i % 3 == 0 && age > 7 && age < 24) {
            const point_t trailing = firework_spark(shell, i, age - 6, rays);
            light(trailing.x + wave(seed + age * 3) / 14, trailing.y + 2,
                  rainbow ? spectrum[(band + 1) % 6] : pale, fade / 2);
        }
    }
}

static void draw_fireworks_town(void)
{
    static const struct {
        uint8_t x, width, eave, height, paint;
    } houses[] = {
        {0, 15, 98, 6, 1},  {12, 14, 102, 5, 0}, {24, 13, 97, 6, 2},  {35, 10, 102, 5, 1},
        {44, 9, 104, 3, 0}, {50, 9, 106, 3, 1},  {65, 8, 105, 3, 1},  {72, 10, 101, 4, 2},
        {80, 12, 98, 6, 0}, {90, 14, 100, 5, 2}, {103, 17, 94, 7, 1},
    };
    const uint16_t walls[] = {RGB(29, 37, 61), RGB(49, 40, 58), RGB(50, 48, 69)};
    const uint16_t window = RGB(247, 171, 83), amber = RGB(255, 203, 121);
    for (unsigned i = 0; i < sizeof(houses) / sizeof(*houses); ++i) {
        const int x = houses[i].x, w = houses[i].width, eave = houses[i].eave;
        const int ridge = eave - houses[i].height;
        const uint16_t wall = terrain_light(walls[houses[i].paint], 3);
        for (int y = eave; y < 112; ++y)
            span(pixels, x, x + w - 1, y, wall);
        const point_t top = {x + w / 2, ridge}, west = {x - 1, eave}, east = {x + w, eave};
        triangle(pixels, top, west, east, terrain_light(RGB(18, 22, 38), 3));
        line(pixels, top, west, RGB(91, 61, 69));
        line(pixels, top, east, RGB(55, 42, 63));
        if (i % 3 == 0)
            line(pixels, (point_t){x + w - 3, eave - 2}, (point_t){x + w - 3, ridge + 1}, RGB(53, 41, 58));
        span(pixels, x + 1, x + w - 1, eave + 1, blend(wall, window, 3));
        for (int col = x + 2; col < x + w - 2; col += 4) {
            for (int row = eave + 4; row < 111; row += 4) {
                const unsigned phase = (clock_tick / 22 + col * 3 + row * 7) % 9;
                const uint16_t glow = phase == 0 ? blend(wall, window, 2) : blend(window, amber, phase);
                span(pixels, col, col + 1, row, glow);
                put(pixels, col, row + 1, blend(wall, glow, 8));
            }
        }
    }
    span(pixels, 0, 57, 112, RGB(105, 67, 55));
    span(pixels, 66, 119, 112, RGB(105, 67, 55));
    for (int y = 113; y < 120; ++y)
        span(pixels, 0, 119, y, RGB(30, 49, 70));
    for (unsigned i = 0; i < 21; ++i) {
        const int x = (i * 19 + 7) % AQUARIUM_WIDTH + wave(clock_tick * 2 + i * 11) / 10;
        const int y = 114 + i % 6;
        const uint16_t color = i % 4 ? RGB(110, 75, 58) : RGB(58, 95, 139);
        span(pixels, x, x + (int)(i % 5), y, terrain_light(blend(RGB(30, 49, 70), color, 11 - (y - 114)), 2));
    }
}

static void draw_fireworks(void)
{
    for (unsigned i = 0; i < 20; ++i) {
        const unsigned seed = fireworks_hash(304 + i * 31);
        const int x = seed % 120, y = (seed >> 8) % 81;
        const int glow = 3 + (wave(clock_tick + i * 23) + 32) / 19;
        light(x, y, RGB(112, 145, 195), glow);
    }
    for (unsigned i = 0; i < FIREWORKS_SHELLS; ++i) {
        const firework_shell_t *shell = &fireworks.shells[i];
        if (shell->rise && !shell->delay)
            draw_firework(shell);
    }
    draw_fireworks_town();
}

static void advance_city_traffic(void)
{
    int next[CITY_CARS];
    const int road_length = CITY_ROAD_LENGTH * FP;
    for (unsigned i = 0; i < CITY_CARS; ++i) {
        const int position = play.traffic[i];
        const int ahead = play.traffic[i ^ 2];
        const int gap = (ahead + road_length - position) % road_length;
        int speed = min_int(16 + i / 2 * 8, max_int(0, gap - 7 * FP));
        if (play.red_signal && position <= CITY_STOP * FP)
            speed = min_int(speed, CITY_STOP * FP - position);
        next[i] = (position + speed) % road_length;
    }
    memcpy(play.traffic, next, sizeof(next));
}

static void advance_play(uint8_t scene)
{
    if (play.toy_time)
        --play.toy_time;
    if (play.meteor_time)
        --play.meteor_time;
    if (play.firefly_time)
        --play.firefly_time;
    if (play.wind_time)
        --play.wind_time;
    if (play.kite_time)
        --play.kite_time;
    if (scene == SCENE_CITY)
        advance_city_traffic();
    if (play.wind_time)
        play.wind = min_int(32, play.wind + 2);
    else if (play.wind)
        --play.wind;
    if (scene == SCENE_GRASS)
        play.rotor += 8 + play.wind;
    if (play.route_count &&
        ++play.route_time > (play.route_count - 1) * ROUTE_STEP_FRAMES + ROUTE_REJOIN_FRAMES) {
        play.route_count = 0;
    }
    for (unsigned i = 0; i < PLAYER_LANTERNS; ++i) {
        if (play.lanterns[i].active && ++play.lanterns[i].age * 3 / 5 > play.lanterns[i].y + 6u) {
            play.lanterns[i].active = false;
        }
    }
}

static point_t toy_position(void)
{
    return (point_t){play.toy.x + wave(clock_tick / 2) / 5, play.toy.y + wave(clock_tick) / 15};
}

static int flow(const aquarium_settings_t *settings)
{
    return settings->current == 2 ? -1 : settings->current == 3 ? 1 : 0;
}

static int fish_mouth_offset(const fish_t *f)
{
    return (5 + f->depth * 2) * FP * f->direction;
}

static void respawn_eaten_fish(void)
{
    for (unsigned i = 0; i < AQUARIUM_MAX_FISH; ++i) {
        if (!respawn_ticks[i] || --respawn_ticks[i])
            continue;
        fish_t *f = &fish[i];
        f->direction = random_below(2) ? 1 : -1;
        f->x = (f->direction > 0 ? -9 : AQUARIUM_WIDTH + 9) * FP;
        f->y = (26 + random_below(15)) * FP;
    }
}

static void end_hunt(unsigned pause)
{
    hunt.hunter = hunt.prey = -1;
    hunt.frames = 0;
    hunt.pause = pause;
    hunt.cover = (point_t){0};
}

static bool near_screen(const fish_t *f, int padding)
{
    return f->x >= padding * FP && f->x <= (AQUARIUM_WIDTH - padding) * FP;
}

static void advance_hunt(const aquarium_settings_t *settings)
{
    if (hunt.bubbles)
        --hunt.bubbles;
    if (hunt.searching)
        --hunt.searching;
    if (hunt.pause)
        --hunt.pause;
    if (settings->scene != SCENE_AQUARIUM || feed_left || settings->fish_count < 3) {
        if (hunt.frames)
            end_hunt(36);
        return;
    }

    const int count = settings->fish_count;
    if (hunt.frames) {
        if (hunt.hunter >= count || hunt.prey >= count || !near_screen(&fish[hunt.hunter], -4) ||
            !near_screen(&fish[hunt.prey], -4) || --hunt.frames == 0) {
            end_hunt(36);
        }
        return;
    }
    if (hunt.pause)
        return;

    int closest = 68 * FP;
    for (int i = 0; i < count; ++i) {
        if (fish[i].depth != MAX_FISH_DEPTH || !near_screen(&fish[i], 8))
            continue;
        for (int j = 0; j < count; ++j) {
            if (fish[j].depth != MIN_FISH_DEPTH || respawn_ticks[j] || hidden_ticks[j] ||
                !near_screen(&fish[j], 8))
                continue;
            const int distance = magnitude(fish[j].x - fish[i].x) + magnitude(fish[j].y - fish[i].y);
            if (distance < closest) {
                closest = distance;
                hunt.hunter = i;
                hunt.prey = j;
            }
        }
    }
    if (hunt.prey >= 0)
        hunt.frames = HUNT_FRAMES;
    else
        hunt.pause = 12;
}

static void chase_prey(fish_t *hunter, const fish_t *prey)
{
    const int dx = prey->x - hunter->x;
    if (magnitude(dx) >= 2 * FP)
        hunter->direction = dx > 0 ? 1 : -1;
    const int mouth_dx = dx - fish_mouth_offset(hunter);
    hunter->x += max_int(-25, min_int(mouth_dx, 25));
    hunter->y += max_int(-15, min_int(prey->y - hunter->y, 15));
}

static void check_bite(void)
{
    if (!hunt.frames)
        return;
    const fish_t *hunter = &fish[hunt.hunter], *prey = &fish[hunt.prey];
    if (!near_screen(prey, 0))
        return;
    const int mouth = hunter->x + fish_mouth_offset(hunter);
    if (magnitude(prey->x - mouth) > 4 * FP || magnitude(prey->y - hunter->y) > 3 * FP)
        return;
    respawn_ticks[hunt.prey] = 60 + random_below(37);
    hunt.bite = (point_t){mouth / FP, hunter->y / FP};
    hunt.bubbles = 12;
    end_hunt(72 + random_below(37));
}

static bool seek_cover(const aquarium_settings_t *settings, unsigned index)
{
    if ((int)index != hunt.prey)
        return false;
    const bool custom_plants = settings->plants == AQUARIUM_CUSTOM_PLANTS && custom_plant.width;
    if (settings->plants >= 3 && !custom_plants) {
        hunt.cover = (point_t){0};
        return false;
    }
    fish_t *prey = &fish[index];
    if (!hunt.cover.x) {
        const int x = prey->x / FP;
        const int bank = x < AQUARIUM_WIDTH / 2 ? 19 : 101;
        if (magnitude(x - bank) > 24)
            return false;
        hunt.cover = (point_t){bank, custom_plants ? 108 : 72};
    }
    const int dx = hunt.cover.x * FP - prey->x, dy = hunt.cover.y * FP - prey->y;
    if (magnitude(dx) <= 3 * FP && magnitude(dy) <= 3 * FP) {
        hidden_ticks[index] = 34;
        prey->direction = hunt.cover.x < AQUARIUM_WIDTH / 2 ? 1 : -1;
        const int offset = custom_plants ? 15 : 12;
        prey->x = (hunt.cover.x + prey->direction * offset) * FP;
        hunt.search = hunt.cover;
        hunt.searcher = hunt.hunter;
        hunt.searching = 28;
        end_hunt(54);
    } else {
        if (magnitude(dx) > FP)
            prey->direction = dx > 0 ? 1 : -1;
        prey->x += max_int(-19, min_int(dx, 19));
        prey->y += max_int(-16, min_int(dy, 16));
    }
    return true;
}

static bool circle_toy(fish_t *f)
{
    if (!play.toy_time || f->depth != MIN_FISH_DEPTH)
        return false;
    const point_t center = toy_position();
    if (magnitude(f->x - center.x * FP) + magnitude(f->y - center.y * FP) > 56 * FP)
        return false;
    const unsigned phase = clock_tick + f->phase;
    const int dx = (center.x + wave(phase) / 3) * FP - f->x;
    const int dy = (center.y + wave(phase + 16) / 6) * FP - f->y;
    if (magnitude(dx) > FP)
        f->direction = dx > 0 ? 1 : -1;
    f->x += max_int(-13, min_int(dx, 13));
    f->y += max_int(-9, min_int(dy, 9));
    return true;
}

void aquarium_step(const aquarium_settings_t *settings)
{
    ++clock_tick;
    advance_play(settings->scene);
    if (burst_age && ++burst_age > 92)
        burst_age = 0;
    if (feed_left > 0 && --feed_left == 0)
        memset(pellets, 0, sizeof(pellets));
    for (unsigned i = 0; i < FOOD_COUNT; ++i) {
        if (!pellets[i].active)
            continue;
        pellets[i].y = min_int(pellets[i].y + 6 + i % 3, 93 * FP);
        pellets[i].x += wave(clock_tick + i * 7) / 16;
    }
    respawn_eaten_fish();
    advance_hunt(settings);
    for (unsigned i = 0; i < settings->fish_count; ++i) {
        fish_t *f = &fish[i];
        if (respawn_ticks[i])
            continue;
        if (hidden_ticks[i] && --hidden_ticks[i])
            continue;
        if (seek_cover(settings, i))
            continue;
        if ((int)i == hunt.hunter) {
            chase_prey(f, &fish[hunt.prey]);
            continue;
        }
        pellet_t *target = NULL;
        int closest = 45 * FP;
        for (unsigned j = 0; j < FOOD_COUNT; ++j) {
            if (!pellets[j].active)
                continue;
            const int distance = magnitude(f->x - pellets[j].x) + magnitude(f->y - pellets[j].y);
            if (distance < closest) {
                target = &pellets[j];
                closest = distance;
            }
        }
        if (target) {
            const int dx = target->x - f->x;
            if (magnitude(dx) >= 2 * FP)
                f->direction = dx > 0 ? 1 : -1;
            if (magnitude(dx - fish_mouth_offset(f)) <= 3 * FP && magnitude(target->y - f->y) <= 3 * FP) {
                target->active = false;
            }
            f->x += max_int(-16, min_int(dx, 16));
            f->y += max_int(-9, min_int(target->y - f->y, 9));
        } else if (hunt.searching && (int)i == hunt.searcher && settings->scene == SCENE_AQUARIUM) {
            const unsigned phase = (28 - hunt.searching) * 2;
            const int dx = (hunt.search.x + wave(phase) / 3) * FP - f->x;
            const int dy = (hunt.search.y + wave(phase + 16) / 6) * FP - f->y;
            if (magnitude(dx) > FP)
                f->direction = dx > 0 ? 1 : -1;
            f->x += max_int(-17, min_int(dx, 17));
            f->y += max_int(-11, min_int(dy, 11));
        } else if (settings->scene != SCENE_AQUARIUM || !circle_toy(f)) {
            int speed = f->speed + (wave(clock_tick + f->phase) + 32) / 16;
            if (settings->current == 0)
                speed = (speed + 1) / 2;
            f->x += speed * f->direction + flow(settings) * 4;
            const int depth_y = (31 + f->depth * 22 + wave(clock_tick / 2 + f->phase) / 4) * FP;
            f->y += max_int(-4, min_int(depth_y - f->y, 4));
        }
        const int margin = 19 * FP;
        if (f->x < -margin)
            f->x = AQUARIUM_WIDTH * FP + margin;
        if (f->x > AQUARIUM_WIDTH * FP + margin)
            f->x = -margin;
    }
    check_bite();
}

static void draw_fish(const fish_t *f)
{
    const int x = f->x / FP;
    const int y = f->y / FP + wave(clock_tick * 2 + f->phase) / 18;
    const int d = f->direction;
    const int rx = 4 + f->depth * 2, ry = 2 + f->depth;
    const int tail_joint = x - d * (rx - 1);
    const int tail_tip = x - d * (rx + 4 + wave(clock_tick * 5 + f->phase) / 16);
    const fish_colors_t *c = &fish_colors[f->color];

    const point_t joint = {tail_joint, y};
    const point_t tail_top = {tail_tip, y - ry - 1};
    const point_t tail_bottom = {tail_tip, y + ry + 1};
    const point_t tail_notch = {tail_tip + 2 * d, y};
    triangle(pixels, joint, tail_top, tail_notch, c->shade);
    triangle(pixels, joint, tail_notch, tail_bottom, c->body);
    line(pixels, joint, tail_top, c->rim);

    triangle(pixels, (point_t){x - 2 * d, y}, (point_t){x - 3 * d, y - ry - 2},
             (point_t){x + 2 * d, y - ry + 1}, c->shade);
    ellipse(pixels, x, y, rx, ry, c->rim);
    ellipse(pixels, x, y, rx - 1, ry - 1, c->body);
    span(pixels, x - rx + 2, x + rx - 2, y + ry - 1, c->shade);
    line(pixels, (point_t){x - 2 * d, y - ry + 1}, (point_t){x - d, y + ry - 1}, c->stripe);
    if (f->depth > 0) {
        put(pixels, x + d * (rx - 2), y - 1, RGB(7, 20, 39));
        put(pixels, x + d * (rx - 1), y - 1, c->stripe);
    }
}

static void draw_sprite_blend(const custom_sprite_t *sprite, int x, int y, int size, bool flip,
                              unsigned opacity)
{
    const int longest = max_int(sprite->width, sprite->height);
    const int width = max_int(1, size * sprite->width / longest);
    const int height = max_int(1, size * sprite->height / longest);
    const int x0 = x - width / 2, y0 = y - height / 2;
    for (int y = 0; y < height; ++y) {
        const uint8_t *row = sprite->image.pixels[sprite->y + y * sprite->height / height];
        for (int x = 0; x < width; ++x) {
            const int sample_x = x * sprite->width / width;
            const int src_x = flip ? sprite->width - 1 - sample_x : sample_x;
            const uint8_t color = row[sprite->x + src_x];
            if (color) {
                if (opacity == 16)
                    put(pixels, x0 + x, y0 + y, sprite->colors[color]);
                else
                    light(x0 + x, y0 + y, sprite->colors[color], opacity);
            }
        }
    }
}

static void draw_sprite(const custom_sprite_t *sprite, int x, int y, int size, bool flip)
{
    draw_sprite_blend(sprite, x, y, size, flip, 16);
}

static void draw_custom_fish(const fish_t *fish, const custom_sprite_t *sprite)
{
    const int y = fish->y / FP + wave(clock_tick * 2 + fish->phase) / 18;
    draw_sprite(sprite, fish->x / FP, y, 14 + 5 * fish->depth, fish->direction < 0);
}

static void draw_plants(const aquarium_settings_t *settings)
{
    if (settings->plants == AQUARIUM_CUSTOM_PLANTS) {
        const custom_sprite_t *sprite = &custom_plant;
        if (!sprite->width)
            return;
        const int bases[] = {23, 96};
        const int longest = max_int(sprite->width, sprite->height);
        for (int plant = 0; plant < 2; ++plant) {
            const int size = 34 - plant * 7;
            const int width = max_int(1, size * sprite->width / longest);
            const int height = max_int(1, size * sprite->height / longest);
            const int phase = (clock_tick / 2 + plant * 7) % 20;
            const int sway = settings->current ? 5 - abs(phase - 10) : 0;
            for (int y = 0; y < height; ++y) {
                const uint8_t *row = sprite->image.pixels[sprite->y + y * sprite->height / height];
                const int start = bases[plant] - width / 2 + sway * (height - 1 - y) / height;
                for (int x = 0; x < width; ++x) {
                    const int source = plant ? width - 1 - x : x;
                    const uint8_t color = row[sprite->x + source * sprite->width / width];
                    if (color)
                        put(pixels, start + x, AQUARIUM_HEIGHT - height + y, sprite->colors[color]);
                }
            }
        }
        return;
    }
    if (settings->plants >= sizeof(plant_colors) / sizeof(*plant_colors))
        return;
    const plant_colors_t *t = &plant_colors[settings->plants];
    const int bases[] = {7, 17, 26, 91, 101, 111};
    const int heights[] = {40, 56, 35, 34, 54, 43};
    for (unsigned i = 0; i < sizeof(bases) / sizeof(*bases); ++i) {
        const int base = bases[i];
        point_t previous = {base, 116};
        const int lean = flow(settings) * 5 + wave(clock_tick + i * 11) / 6;
        for (int y = 1; y <= heights[i]; ++y) {
            const point_t next = {base + (lean * y * y) / (heights[i] * heights[i]), 116 - y};
            line(pixels, previous, next, y * 4 > heights[i] * 3 ? t->light : t->mid);
            if (y % 7 == 4 && y + 2 < heights[i]) {
                const int side = (y / 7 + i) % 2 == 0 ? -1 : 1;
                const int top = 116 - heights[i];
                const point_t tip = {next.x + side * (5 + (heights[i] - y) / 6), max_int(top, next.y - 5)};
                triangle(pixels, next, (point_t){next.x, max_int(top, next.y - 4)}, tip, t->shade);
                line(pixels, next, tip, t->mid);
                put(pixels, tip.x, tip.y, t->light);
            }
            previous = next;
        }
    }
}

static void draw_crab(void)
{
    const uint16_t shell = RGB(245, 98, 67), rim = RGB(255, 164, 94);
    const uint16_t shadow = RGB(177, 52, 48), eye = RGB(255, 236, 178);
    const int travel = 36;
    const int stride = (clock_tick / 3) % (2 * travel);
    const int x = (AQUARIUM_WIDTH - travel) / 2 + min_int(stride, 2 * travel - stride);
    const int y = AQUARIUM_HEIGHT - 9;
    if (custom_crab.width) {
        draw_sprite(&custom_crab, x, y, 23, stride >= travel);
        return;
    }
    const unsigned step = clock_tick / 3;

    for (int side = -1; side <= 1; side += 2) {
        for (int leg = 0; leg < 3; ++leg) {
            const int lifted = (step + leg + (side > 0)) % 2;
            const point_t joint = {x + side * (8 - leg), y + leg};
            const point_t foot = {x + side * (11 - leg * 2), y + 3 + leg - lifted};
            line(pixels, (point_t){x + side * (5 - leg), y + 1}, joint, shadow);
            line(pixels, joint, foot, shell);
        }

        const unsigned pinch = (clock_tick / 5 + (side > 0) * 2) % 4;
        const int claw_x = x + side * 11;
        const int claw_y = y - 5 - (pinch == 2);
        line(pixels, (point_t){x + side * 5, y}, (point_t){claw_x, claw_y + 1}, shell);
        ellipse(pixels, claw_x, claw_y, 2, 1, shell);
        line(pixels, (point_t){claw_x - side, claw_y}, (point_t){claw_x, claw_y - 3}, rim);
        line(pixels, (point_t){claw_x + side, claw_y}, (point_t){claw_x + side * (pinch ? 1 : 3), claw_y - 2},
             rim);

        line(pixels, (point_t){x + side * 3, y - 2}, (point_t){x + side * 3, y - 5}, shadow);
        put(pixels, x + side * 3, y - 5, eye);
    }

    ellipse(pixels, x, y, 6, 3, shell);
    span(pixels, x - 3, x + 3, y - 2, rim);
    span(pixels, x - 3, x + 3, y + 2, shadow);
}

static void bubble(int x, int y, int r)
{
    const uint16_t edge = RGB(76, 195, 220);
    for (int offset = 1 - r; offset < r; ++offset) {
        light(x + offset, y - r, edge, 9);
        light(x + offset, y + r, edge, 5);
        light(x - r, y + offset, edge, 7);
        light(x + r, y + offset, edge, 8);
    }
    light(x - r + 1, y - r + 1, RGB(208, 253, 255), 13);
}

static void draw_bubbles(const aquarium_settings_t *settings)
{
    const unsigned normal = (settings->bubbles * BUBBLE_COUNT + 99) / 100;
    for (unsigned i = 0; i < normal; ++i) {
        const bubble_t *b = &bubbles[i];
        const int rise = (b->start_y + (clock_tick * b->speed / 5)) % 108;
        const int x = b->x + wave(clock_tick + i * 11) / 9 + flow(settings) * rise / 13;
        bubble(x, 111 - rise, b->radius);
    }
    if (burst_age) {
        for (int i = 0; i < 16; ++i) {
            const int age = (int)burst_age - i * 2;
            if (age < 0)
                continue;
            const int x = 60 + (i % 5 - 2) * (4 + age / 10) + wave(age + i * 8) / 6;
            const int y = 113 - age * (3 + i % 4) / 2;
            bubble(x, y, 1 + i % 3);
        }
    }
}

static void draw_calibration(void)
{
    const uint16_t white = RGB(230, 249, 255);
    triangle(pixels, (point_t){60, 16}, (point_t){47, 42}, (point_t){73, 42}, white);
    for (int y = 42; y < 84; ++y)
        span(pixels, 57, 63, y, white);
    const uint16_t cyan = RGB(62, 226, 246), amber = RGB(255, 164, 73);
    for (int y = 49; y <= 63; ++y)
        span(pixels, 16, 18, y, cyan);
    for (int y = 61; y <= 63; ++y)
        span(pixels, 16, 27, y, cyan);
    for (int y = 49; y <= 63; ++y)
        span(pixels, 91, 93, y, amber);
    for (int y = 49; y <= 56; ++y) {
        if (y == 49 || y == 56)
            span(pixels, 92, 100, y, amber);
        else
            span(pixels, 99, 101, y, amber);
    }
    line(pixels, (point_t){95, 56}, (point_t){102, 63}, amber);
    line(pixels, (point_t){94, 56}, (point_t){101, 63}, amber);
}

typedef struct {
    uint16_t light, color, shade;
} sky_colors_t;

static const sky_colors_t cloud_colors[] = {
    {RGB(255, 215, 164), RGB(208, 127, 110), RGB(90, 57, 97)},
    {RGB(255, 156, 129), RGB(181, 84, 139), RGB(78, 42, 99)},
    {RGB(116, 161, 206), RGB(65, 98, 153), RGB(29, 46, 85)},
    {RGB(253, 255, 255), RGB(218, 237, 250), RGB(111, 160, 191)},
    {RGB(148, 175, 193), RGB(92, 116, 138), RGB(53, 73, 99)},
};

static void draw_sun(uint8_t sky, bool horizon)
{
    const bool dusk = sky == SKY_SUNSET;
    const int x = dusk ? 78 : 42;
    const int y = dusk ? (horizon ? 87 : 94) : 83;
    const int radius = dusk ? (horizon ? 25 : 17) : 15;
    const uint16_t bright = dusk ? RGB(255, 183, 111) : RGB(255, 239, 167);
    const uint16_t deep = dusk ? RGB(244, 79, 108) : RGB(251, 136, 83);
    int edge = radius;
    for (int dy = 0; dy <= radius; ++dy) {
        while (edge * edge + dy * dy > radius * radius)
            --edge;
        span(pixels, x - edge, x + edge, y - dy, blend(deep, bright, 8 + dy * 8 / radius));
        if (dy)
            span(pixels, x - edge, x + edge, y + dy, blend(deep, bright, 8 - dy * 8 / radius));
    }

    for (int band = 0; band < 3; ++band) {
        const int half = radius + 8 - band * 5;
        const int row = y + 6 + band * 5;
        const int gap = max_int(3, half - 5);
        const uint16_t glow = blend(0, deep, 7 - band * 2);
        span(pixels, x - half, x - gap, row, glow);
        span(pixels, x + gap, x + half, row, glow);
    }
}

static void draw_night(void)
{
    const point_t stars[] = {
        {7, 7},    {21, 17}, {35, 7},  {49, 16}, {64, 6},   {83, 13},  {102, 5},  {112, 22}, {11, 38},
        {30, 34},  {45, 28}, {62, 33}, {96, 29}, {108, 40}, {18, 53},  {35, 59},  {59, 49},  {73, 56},
        {107, 57}, {10, 70}, {23, 79}, {47, 75}, {66, 88},  {112, 77}, {39, 101}, {92, 96},  {15, 103},
    };
    const uint16_t starlight = RGB(218, 234, 255);
    for (unsigned i = 0; i < sizeof(stars) / sizeof(*stars); ++i) {
        const int x = stars[i].x, y = stars[i].y;
        const unsigned strength = 7 + (wave(clock_tick + i * 19) + 32) / 9;
        put(pixels, x, y, blend(0, starlight, strength));
        if (i % 5 == 1) {
            const uint16_t glow = blend(0, starlight, strength / 3);
            span(pixels, x - 1, x + 1, y + 1, glow);
            put(pixels, x, y - 1, glow);
        }
    }
    crescent(pixels, (point_t){83, 43}, (point_t){10, 11}, (point_t){87, 39}, (point_t){9, 10},
             RGB(214, 231, 253));
}

static void draw_cloud(int x, int y, int size, const sky_colors_t *c)
{
    const int scale = size > 11 ? 2 : 1;
    ellipse(pixels, x - size / 2, y - 2, size / 2 + 3, 3 * scale, c->color);
    ellipse(pixels, x + 2, y - 2 * scale, size / 2 + 2, 4 * scale, c->color);
    ellipse(pixels, x + size / 2, y - 1, size / 2 + 3, 2 * scale + 1, c->color);
    span(pixels, x - size + 2, x + size - 1, y + 1, c->shade);
    span(pixels, x - size / 3, x + size / 4, y - 4 * scale, c->light);
    span(pixels, x - size + 3, x - size / 2, y - 2 * scale, c->light);
}

static void draw_clouds(uint8_t sky, bool dense)
{
    static const int start[] = {42, 89, 134, 173};
    static const int heights[] = {20, 32, 13, 43};
    const int track = AQUARIUM_WIDTH + 56;
    const sky_colors_t *c = &cloud_colors[sky];
    if (sky == SKY_RAIN) {
        const int drift = (clock_tick / 3) % track;
        for (int i = 0; i < (dense ? 8 : 6); ++i) {
            const int x = (35 + i * 31 + track - drift) % track - 28;
            const int y = 16 + (i * 13) % 31;
            draw_cloud(x, y, 14 + i % 4 * 3, c);
        }
        return;
    }
    for (int i = 0; i < (dense ? 8 : 4); ++i) {
        const int speed_divisor = dense ? 2 + i % 2 : 2;
        const int drift = (clock_tick / speed_divisor) % track;
        const int origin = dense ? 18 + i * 22 : start[i];
        const int x = (origin + track - drift) % track - 28;
        const int y = dense ? 13 + (i * 17) % 39 : heights[i];
        const int size = dense && i % 3 == 0 ? 8 : 11 + (i % 3) * 3;
        draw_cloud(x, y, size, c);
    }
}

static void draw_rain(bool foreground)
{
    const uint16_t color = foreground ? RGB(138, 187, 220) : RGB(112, 165, 205);
    const int height = AQUARIUM_HEIGHT + 9;
    const int width = AQUARIUM_WIDTH + 12;
    for (unsigned i = 0; i < (foreground ? 26 : 57); ++i) {
        const unsigned seed = i + (foreground ? 57 : 0);
        const unsigned speed = (foreground ? 5 : 3) + i % 3;
        const int travel = (clock_tick * speed + seed * 31 + seed * seed * 7) % height;
        const int x = (seed * 73 + seed * seed * 11 + width - travel / 2) % width - 6;
        const int y = travel - 4;
        const int length = (foreground ? 4 : 3) + i % 3;
        for (int offset = 0; offset < length; ++offset) {
            light(x - offset / 2, y + offset, color, (foreground ? 8 : 5) + 2 * offset / length);
        }
    }
}

static int contour_at(const point_t *ridge, size_t count, int x)
{
    size_t i = 1;
    while (i + 1 < count && x > ridge[i].x)
        ++i;
    const point_t a = ridge[i - 1], b = ridge[i];
    return a.y + (b.y - a.y) * (x - a.x) / (b.x - a.x);
}

static void draw_mountains(void)
{
    static const point_t ridges[][11] = {
        {{0, 100},
         {13, 95},
         {25, 99},
         {38, 90},
         {48, 85},
         {59, 79},
         {72, 81},
         {83, 91},
         {96, 95},
         {110, 93},
         {119, 96}},
        {{0, 110},
         {13, 107},
         {26, 99},
         {37, 97},
         {47, 101},
         {60, 106},
         {75, 108},
         {87, 104},
         {99, 100},
         {110, 105},
         {119, 103}},
        {{0, 110},
         {11, 104},
         {23, 106},
         {34, 112},
         {46, 116},
         {59, 111},
         {73, 113},
         {86, 116},
         {97, 112},
         {108, 108},
         {119, 110}},
    };
    const uint16_t edge[] = {RGB(224, 120, 157), RGB(148, 112, 175), RGB(91, 147, 177)};
    const uint16_t base[] = {RGB(165, 83, 132), RGB(104, 79, 136), RGB(66, 102, 127)};
    for (unsigned layer = 0; layer < sizeof(ridges) / sizeof(*ridges); ++layer) {
        for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
            const int top = contour_at(ridges[layer], sizeof(ridges[layer]) / sizeof(*ridges[layer]), x);
            for (int y = top; y < AQUARIUM_HEIGHT; ++y) {
                put(pixels, x, y, blend(edge[layer], base[layer], min_int(16, 2 + (y - top) * 2)));
            }
        }
    }
}

static void draw_turbine(int x, int ground, int height, int rotor, unsigned phase, const sky_colors_t *c)
{
    const int hub = ground - height;
    const int foot = height > 36 ? 2 : 1;
    triangle(pixels, (point_t){x, hub}, (point_t){x - foot, ground}, (point_t){x + foot, ground}, c->color);
    line(pixels, (point_t){x, hub}, (point_t){x - foot, ground}, c->light);
    line(pixels, (point_t){x + 1, hub + 5}, (point_t){x + foot, ground}, c->shade);
    for (unsigned blade = 0; blade < 3; ++blade) {
        const unsigned angle = phase + 21 * blade;
        const point_t tip = {x + wave(angle + 16) * rotor / 32, hub + wave(angle) * rotor / 32};
        const point_t root = {x + wave(angle + 32) / 13, hub + wave(angle + 16) / 13};
        triangle(pixels, (point_t){x, hub}, root, tip, c->light);
        line(pixels, (point_t){x, hub}, tip, c->color);
    }
    ellipse(pixels, x, hub, height > 36 ? 2 : 1, 1, c->light);
}

static void draw_grass(uint8_t sky)
{
    const sky_colors_t day = {RGB(173, 211, 85), RGB(97, 157, 60), RGB(29, 90, 53)};
    const sky_colors_t dawn = {RGB(227, 205, 109), RGB(117, 151, 83), RGB(60, 88, 65)};
    const sky_colors_t dusk = {RGB(202, 163, 83), RGB(140, 113, 55), RGB(73, 60, 56)};
    const sky_colors_t night = {RGB(85, 143, 125), RGB(48, 98, 94), RGB(20, 54, 65)};
    const sky_colors_t wet = {RGB(126, 184, 142), RGB(57, 123, 94), RGB(25, 68, 61)};
    const sky_colors_t *c = sky == SKY_DAY       ? &day
                            : sky == SKY_SUNRISE ? &dawn
                            : sky == SKY_SUNSET  ? &dusk
                            : sky == SKY_RAIN    ? &wet
                                                 : &night;
    const int resting_lean = sky == SKY_RAIN ? 4 : 2;
    for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
        const int ridge = 94 + wave(33 + x / 2) / 13 + wave(x * 2) / 22;
        for (int y = ridge; y < AQUARIUM_HEIGHT; ++y) {
            put(pixels, x, y, terrain_light(blend(c->color, c->shade, min_int(16, 4 + (y - ridge) / 2)), 2));
        }
    }
    for (int row = 0; row < 5; ++row) {
        for (int x = -(row & 1); x < AQUARIUM_WIDTH; x += 2) {
            const unsigned seed = (x + 3) * 73u + row * 111u;
            const int y = 94 + row * 6 + wave(33 + x / 2) / 13 + (int)(seed % 4);
            const int height = 3 + row / 2 + (int)(seed % 4) - play.wind / 17;
            const int lean =
                resting_lean + play.wind / 5 + wave(clock_tick * 2 + play.rotor / 4 - x * 2 + row * 7) / 10;
            const uint16_t color = blend(c->color, c->light, 3 + seed % 11);
            const point_t joint = {x + lean / 2, y - height / 2};
            line(pixels, (point_t){x, y}, joint, terrain_light(c->color, 2));
            line(pixels, joint, (point_t){x + lean, y - height}, color);
        }
    }
}

static void draw_kite(uint8_t sky)
{
    const int x = 81 + play.wind / 5 + wave(clock_tick) / 9;
    const int y = 67 - play.wind + wave(clock_tick + 8) / 8;
    const uint16_t cord = sky == SKY_NIGHT ? RGB(97, 130, 168) : RGB(115, 144, 158);
    const uint16_t pink = RGB(248, 137, 162), red = RGB(230, 82, 102);
    line(pixels, (point_t){x, y + 6}, (point_t){68, 96}, cord);
    if (custom_kite.width) {
        draw_sprite(&custom_kite, x, y, 17, play.wind > 11);
        return;
    }
    triangle(pixels, (point_t){x, y - 5}, (point_t){x - 5, y}, (point_t){x, y + 7}, red);
    triangle(pixels, (point_t){x, y - 5}, (point_t){x + 5, y}, (point_t){x, y + 7}, pink);
    put(pixels, x - 1, y + 8, red);
    put(pixels, x - 3, y + 11, pink);
}

static void draw_fireflies(void)
{
    const int age = 120 - play.firefly_time;
    const uint16_t gold = RGB(219, 255, 132);
    for (unsigned i = 0; i < 13; ++i) {
        const int x = play.fireflies.x + (int)(i % 7) * (3 + age / 22) - 13 + wave(clock_tick + i * 19) / 8;
        const int y = play.fireflies.y - (int)(i % 4) * 4 - age / (4 + (int)(i % 4)) +
                      wave(clock_tick * 2 + i * 5) / 10;
        const unsigned strength =
            min_int(12, 4 + play.firefly_time / 14) + (wave(clock_tick * 3 + i * 11) + 32) / 18;
        light(x, y, gold, strength);
        if (strength > 11)
            light(x + 1, y, gold, 4);
    }
}

static void draw_prairie(uint8_t sky, bool show_clouds, bool cycling)
{
    if (sky == SKY_NIGHT)
        draw_night();
    else if (sky == SKY_SUNSET || sky == SKY_SUNRISE)
        draw_sun(sky, true);
    if (show_clouds)
        draw_clouds(sky, true);
    if (sky == SKY_RAIN)
        draw_rain(false);
    const sky_colors_t *c = &cloud_colors[sky];
    const sky_colors_t far = {c->color, blend(c->color, c->shade, 5), c->shade};
    const unsigned rotor = play.rotor / 8;
    draw_turbine(23, 96, 26, 11, rotor + 8, &far);
    draw_turbine(99, 97, 32, 13, rotor + 23, &far);
    draw_turbine(60, 98, 43, 21, rotor, c);
    if (play.kite_time)
        draw_kite(sky);
    draw_grass(sky);
    if (sky == SKY_RAIN)
        draw_rain(true);
    if ((sky == SKY_NIGHT || cycling) && play.firefly_time)
        draw_fireflies();
}

static void draw_meteor(void)
{
    const int age = 28 - (int)play.meteor_time;
    const int x = play.meteor.x + age * 3, y = play.meteor.y + age;
    const point_t head = {x, y}, tail = {x - 16, y - 5};
    line(pixels, tail, head, RGB(54, 91, 156));
    line(pixels, (point_t){x - 8, y - 3}, head, RGB(152, 195, 247));
    put(pixels, x, y, RGB(255, 238, 203));
}

static void draw_birds(uint8_t sky)
{
    static const int start[] = {62, 105, 148, 176, 30};
    static const int heights[] = {64, 56, 76, 82, 72};
    const bool cool = sky == SKY_NIGHT || sky == SKY_RAIN;
    const uint16_t wing = cool ? RGB(116, 153, 212) : RGB(196, 159, 189);
    const uint16_t body = cool ? RGB(216, 233, 255) : RGB(255, 225, 175);
    const uint16_t bill = RGB(244, 153, 103);
    const unsigned track = AQUARIUM_WIDTH + 56;
    for (unsigned i = 0; i < sizeof(start) / sizeof(*start); ++i) {
        int x = (int)((start[i] + (clock_tick / (i % 2 + 1)) % track) % track) - 25;
        int y = heights[i] + wave(clock_tick * 2 + i * 17) / 9;
        int direction = 1;
        if (sky == SKY_NIGHT && play.meteor_time) {
            const int age = 28 - play.meteor_time;
            const int spread = min_int(age, 28 - age);
            x += i % 2 ? spread : -spread;
            y += i % 3 == 0 ? spread : -spread / 2;
        }
        if (play.route_count && i == play.route_bird) {
            const unsigned duration = (play.route_count - 1) * ROUTE_STEP_FRAMES;
            if (play.route_time < duration) {
                const unsigned at = play.route_time / ROUTE_STEP_FRAMES;
                const int elapsed = play.route_time % ROUTE_STEP_FRAMES;
                const uint8_t *from = play.route + at * 2, *to = from + 2;
                x = from[0] + (to[0] - from[0]) * elapsed / ROUTE_STEP_FRAMES;
                y = from[1] + (to[1] - from[1]) * elapsed / ROUTE_STEP_FRAMES;
                if (to[0] < from[0])
                    direction = -1;
            } else {
                const int elapsed = play.route_time - duration;
                const uint8_t *end = play.route + (play.route_count - 1) * 2;
                if (x < end[0])
                    direction = -1;
                x = end[0] + (x - end[0]) * elapsed / ROUTE_REJOIN_FRAMES;
                y = end[1] + (y - end[1]) * elapsed / ROUTE_REJOIN_FRAMES;
            }
        }
        if (custom_bird.width && i % 2 == 0) {
            draw_sprite(&custom_bird, x, y, 21 + i, direction < 0);
            continue;
        }
        const int flap = wave(clock_tick * 5 + i * 9) / 6;
        const point_t shoulder = {x - direction, y};
        const point_t far = {x - 4 * direction, y - 2 + flap / 2};
        const point_t near = {x - 7 * direction, y + flap};
        triangle(pixels, shoulder, far, (point_t){x - direction, y - 4 + flap / 2}, wing);
        triangle(pixels, shoulder, near, (point_t){x - 3 * direction, y + 2}, wing);
        line(pixels, shoulder, near, body);
        span(pixels, x - 3 - (direction > 0), x + 3 + (direction < 0), y, body);
        put(pixels, x + 2 * direction, y - 1, body);
        put(pixels, x + 4 * direction, y, bill);
    }
}

typedef struct {
    uint16_t cloud_shadow, horizon, sun, haze, far, mid, near, lamp, glass;
    uint8_t window_activity;
} city_palette_t;

static const city_palette_t city_palettes[] = {
    {RGB(69, 53, 105), RGB(246, 147, 124), RGB(255, 233, 178), RGB(222, 130, 153), RGB(160, 88, 123),
     RGB(92, 63, 101), RGB(18, 35, 54), RGB(255, 209, 137), RGB(78, 123, 140), 14},
    {RGB(98, 117, 121), RGB(183, 199, 186), RGB(213, 230, 202), RGB(184, 201, 188), RGB(144, 164, 151),
     RGB(77, 104, 100), RGB(19, 42, 48), RGB(222, 222, 176), RGB(112, 145, 136), 10},
    {RGB(29, 81, 132), RGB(153, 216, 229), RGB(255, 250, 208), RGB(154, 209, 223), RGB(97, 158, 177),
     RGB(55, 107, 141), RGB(22, 49, 72), RGB(244, 224, 172), RGB(101, 167, 193), 5},
    {RGB(60, 67, 117), RGB(255, 180, 129), RGB(255, 244, 196), RGB(244, 163, 148), RGB(176, 113, 143),
     RGB(105, 78, 113), RGB(27, 38, 63), RGB(255, 217, 153), RGB(106, 142, 165), 11},
    {RGB(36, 57, 83), RGB(116, 146, 172), RGB(157, 176, 192), RGB(98, 126, 152), RGB(93, 122, 145),
     RGB(55, 81, 109), RGB(19, 34, 55), RGB(250, 195, 115), RGB(94, 143, 179), 14},
    {RGB(38, 48, 84), RGB(96, 107, 154), RGB(151, 173, 213), RGB(72, 92, 136), RGB(71, 84, 125),
     RGB(44, 58, 95), RGB(18, 30, 55), RGB(255, 202, 139), RGB(104, 151, 180), 18},
};

static void city_sky(uint8_t mode, const city_palette_t *c, bool show_clouds)
{
    if (mode == CITY_RAIN) {
        if (show_clouds)
            draw_clouds(SKY_RAIN, false);
        draw_rain(false);
        return;
    }
    if (mode == CITY_NIGHT) {
        draw_night();
    } else {
        const point_t sun[] = {{86, 45}, {96, 25}, {94, 21}, {28, 47}};
        const int radius[] = {17, 5, 7, 14};
        ellipse(pixels, sun[mode].x, sun[mode].y, radius[mode], radius[mode], c->sun);
    }
    if (!show_clouds)
        return;

    static const point_t clouds[] = {{42, 13}, {103, 19}, {149, 9}, {58, 31}, {136, 40}};
    const uint16_t body = blend(c->haze, c->sun, mode == CITY_CLEAR ? 12 : 5);
    const uint16_t edge = blend(c->cloud_shadow, c->haze, 9);
    const int track = AQUARIUM_WIDTH + 48;
    const unsigned cloud_count = mode == CITY_HAZE ? 5 : 4;
    for (unsigned i = 0; i < cloud_count; ++i) {
        const int drift = (clock_tick / (i % 2 + 3)) % track;
        const int x = (clouds[i].x + track - drift) % track - 24;
        const int y = clouds[i].y, half = 11 + i % 3 * 3;
        span(pixels, x - half + 4, x + half - 5, y - 2, edge);
        span(pixels, x - half + 1, x + half - 1, y - 1, body);
        span(pixels, x - half - 3, x + half + 4, y, body);
        span(pixels, x - half + 2, x + half - 3, y + 1, edge);
    }
}

typedef struct {
    uint8_t x, top, width, roof;
} city_building_t;

static void city_building(city_building_t b, int bottom, unsigned layer, uint32_t seed,
                          const city_palette_t *c)
{
    const int left = b.x, right = b.x + b.width - 1, top = b.top;
    const uint16_t base = terrain_light(layer == 0   ? c->far
                                        : layer == 1 ? c->mid
                                                     : c->near,
                                        layer == 2 ? 3 : 2);
    const uint16_t wall = blend(base, c->horizon, layer == 0 ? 2 : 1);
    const uint16_t shadow = blend(base, 0, 3);
    const int side = right - b.width / 4;
    for (int y = top; y <= bottom; ++y) {
        span(pixels, left, side, y, wall);
        span(pixels, side + 1, right, y, shadow);
    }
    const int crown = left + b.width / 2;
    if (b.roof & 1)
        span(pixels, left + 2, right - 2, top - 1, base);
    if (b.roof & 2) {
        line(pixels, (point_t){crown, top}, (point_t){crown, top - 5}, shadow);
        span(pixels, crown - 2, crown + 1, top - 3, shadow);
        if ((clock_tick / 9 + seed) % 4 < 2)
            put(pixels, crown, top - 5, RGB(228, 86, 90));
    }
    if (b.roof & 4) {
        span(pixels, left + 1, left + b.width / 2, top - 2, base);
        span(pixels, left + 2, left + 3, top - 3, base);
    }
    const int row_step = layer == 2 ? 5 : 4;
    for (int y = top + 3, row = 0; y < bottom - 2; y += row_step, ++row) {
        for (int x = left + 2, col = 0; x < right - 1; x += 3, ++col) {
            const unsigned slot = seed * 31 + row * 17 + col * 29;
            const unsigned pattern = (slot ^ (slot >> 3)) % 20;
            const unsigned wave_index = (clock_tick / (18 + slot % 13) + slot) % 32;
            const bool lit =
                pattern < c->window_activity / 2 || (pattern < c->window_activity && wave_index < 14);
            const uint16_t light_color = slot % 4 == 0 ? c->glass : c->lamp;
            const uint16_t color = lit ? blend(base, light_color, 7 + layer * 3) : blend(base, c->glass, 4);
            put(pixels, x, y, color);
            if (layer >= 1 && x + 1 <= side)
                put(pixels, x + 1, y, color);
            if (lit && layer == 2)
                put(pixels, x, y + 1, blend(color, base, 5));
        }
    }
}

static void city_traffic(const city_palette_t *c, bool wet)
{
    enum { LEFT_PORTAL = 23, RIGHT_PORTAL = 97, ROAD_TOP = 93 };
    const uint16_t road = wet ? RGB(54, 74, 96) : RGB(41, 54, 74);
    const uint16_t centerline = RGB(115, 128, 145);
    const uint16_t deck = terrain_light(blend(c->near, c->glass, 7), 3);
    span(pixels, 0, AQUARIUM_WIDTH - 1, ROAD_TOP - 2, deck);
    for (int row = ROAD_TOP - 1; row <= ROAD_TOP + 10; ++row)
        span(pixels, 0, AQUARIUM_WIDTH - 1, row, road);
    span(pixels, 0, AQUARIUM_WIDTH - 1, ROAD_TOP + 11, deck);
    if (wet) {
        for (int x = LEFT_PORTAL + 1; x < RIGHT_PORTAL - 3; x += 6) {
            const int row = ROAD_TOP + 3 + x % 8;
            const unsigned shimmer = 3 + (wave(clock_tick * 3 + x * 11) + 32) / 16;
            span(pixels, x, x + 3, row, blend(road, c->glass, shimmer));
        }
    }
    for (int x = LEFT_PORTAL; x < RIGHT_PORTAL; x += 8)
        span(pixels, x, x + 3, ROAD_TOP + 4, centerline);

    const uint16_t car_colors[] = {RGB(96, 186, 218), RGB(211, 121, 112), RGB(184, 162, 215),
                                   RGB(146, 181, 178)};
    for (unsigned i = 0; i < sizeof(car_colors) / sizeof(*car_colors); ++i) {
        const int direction = i % 2 ? -1 : 1;
        const int position = play.traffic[i] / FP;
        const int x = direction > 0 ? position - 5 : 124 - position;
        const int y = ROAD_TOP + (direction > 0 ? 2 : 8);
        if (x + 2 < LEFT_PORTAL || x - 2 > RIGHT_PORTAL)
            continue;
        span(pixels, max_int(x - 2, LEFT_PORTAL), min_int(x + 2, RIGHT_PORTAL), y, car_colors[i]);
        if (x >= LEFT_PORTAL && x <= RIGHT_PORTAL)
            put(pixels, x, y - 1, blend(car_colors[i], c->glass, 8));
        const int head = x + direction * 2, tail = x - direction * 2;
        if (head >= LEFT_PORTAL && head <= RIGHT_PORTAL) {
            const uint16_t headlight = RGB(255, 241, 172);
            put(pixels, head, y, headlight);
            if (wet) {
                span(pixels, max_int(LEFT_PORTAL, head - 1), min_int(RIGHT_PORTAL, head + 1), y + 1,
                     blend(road, headlight, 8));
                light(head, y + 2, headlight, 4);
            }
        }
        if (tail >= LEFT_PORTAL && tail <= RIGHT_PORTAL) {
            const bool brake = play.red_signal && position >= CITY_STOP - 15 && position <= CITY_STOP;
            const uint16_t taillight = brake ? RGB(255, 60, 77) : RGB(166, 54, 72);
            put(pixels, tail, y, taillight);
            if (wet)
                light(tail, y + 1, taillight, 9);
        }
    }

    const uint16_t portal_edge = terrain_light(blend(c->near, c->glass, 9), 3);
    for (int side = 0; side < 2; ++side) {
        const int edge = side == 0 ? LEFT_PORTAL : RIGHT_PORTAL;
        const int from = side == 0 ? 0 : edge + 1, to = side == 0 ? edge - 1 : AQUARIUM_WIDTH - 1;
        for (int y = ROAD_TOP - 1; y <= ROAD_TOP + 10; ++y) {
            span(pixels, from, to, y, blend(c->near, road, 4 + y % 4));
        }
        line(pixels, (point_t){edge, ROAD_TOP + 1}, (point_t){edge, ROAD_TOP + 10}, portal_edge);
        span(pixels, edge - 1, edge + 1, ROAD_TOP, portal_edge);
        const uint16_t signal = play.red_signal ? RGB(255, 70, 76) : RGB(104, 232, 150);
        put(pixels, edge, ROAD_TOP + 1, signal);
        put(pixels, edge, ROAD_TOP + 2, signal);
    }
}

static void draw_city(uint8_t mode, bool show_clouds)
{
    static const city_building_t skyline[][12] = {
        {{0, 49, 12, 4},
         {10, 39, 12, 3},
         {20, 45, 10, 1},
         {29, 33, 13, 6},
         {41, 47, 8, 4},
         {49, 37, 10, 2},
         {58, 48, 11, 5},
         {68, 34, 12, 4},
         {79, 53, 8, 0},
         {87, 47, 10, 1},
         {104, 37, 8, 3},
         {111, 44, 9, 4}},
        {{0, 63, 12, 1},
         {11, 56, 13, 6},
         {22, 66, 12, 1},
         {32, 54, 11, 2},
         {42, 62, 12, 5},
         {53, 57, 14, 3},
         {65, 72, 8, 4},
         {72, 59, 12, 2},
         {83, 68, 9, 1},
         {91, 56, 13, 6},
         {103, 65, 11, 0},
         {112, 61, 8, 1}},
        {{0, 74, 15, 3},
         {13, 69, 12, 2},
         {24, 83, 12, 5},
         {34, 78, 13, 4},
         {46, 85, 10, 0},
         {52, 73, 15, 3},
         {66, 83, 9, 1},
         {73, 86, 11, 6},
         {82, 77, 13, 1},
         {93, 79, 11, 2},
         {101, 72, 11, 3},
         {111, 79, 9, 4}},
    };
    const city_palette_t *c = &city_palettes[mode];
    city_sky(mode, c, show_clouds);
    for (unsigned layer = 0; layer < sizeof(skyline) / sizeof(*skyline); ++layer) {
        for (unsigned i = 0; i < sizeof(skyline[layer]) / sizeof(*skyline[layer]); ++i) {
            city_building(skyline[layer][i], 112, layer, 3 + layer * 37 + i * 11, c);
        }
        if (mode == CITY_HAZE && layer < 2) {
            for (int y = 54 + layer * 13; y < 74 + layer * 15; ++y) {
                for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
                    if (pixels[y][x])
                        light(x, y, c->haze, 2 + (wave(clock_tick / 4 + y + x / 7) + 32) / 16);
                }
            }
        }
    }
    city_traffic(c, mode == CITY_RAIN);
    if (custom_sign.width)
        draw_sprite(&custom_sign, 59, 68, 23, false);
    for (int y = 113; y < AQUARIUM_HEIGHT; ++y)
        span(pixels, 0, AQUARIUM_WIDTH - 1, y, terrain_light(blend(c->near, 0, 7), 2));
    for (int i = 0; i < 9; ++i) {
        const int x = 5 + i * 14 + wave(clock_tick + i * 9) / 28;
        span(pixels, x, x + 4 + i % 3, 114 + i % 5, terrain_light(blend(c->near, c->glass, 3), 3));
    }
    if (mode == CITY_RAIN)
        draw_rain(true);
}

static void draw_lantern_background(void)
{
    const uint16_t star = RGB(170, 197, 211);
    for (unsigned i = 0; i < 54; ++i) {
        const int x = (7 + i * 41 + i * i * 3) % 120, y = (3 + i * 13 + i * i * 5) % 83;
        const unsigned strength = 5 + (wave(clock_tick / 2 + i * 17) + 32) / 12;
        light(x, y, star, strength);
    }
    for (int x = 0; x < AQUARIUM_WIDTH; ++x) {
        const int ridge = 89 - (wave(x * 2 + 11) + 32) / 18;
        for (int y = ridge; y < 91; ++y)
            put(pixels, x, y, RGB(40, 61, 85));
    }
    for (int y = 91; y < AQUARIUM_HEIGHT; ++y) {
        span(pixels, 0, AQUARIUM_WIDTH - 1, y, blend(RGB(57, 82, 109), RGB(26, 42, 63), (y - 91) / 2));
    }
    for (unsigned i = 0; i < 34; ++i) {
        const int y = 92 + (i * 13) % 25, x = (i * 31 + i * i * 3) % 129 - 7;
        const int width = 3 + (i % 5) * 2;
        const int shimmer = (wave(clock_tick / 2 + i * 9) + 32) / 16;
        span(pixels, x, x + width, y, blend(RGB(31, 55, 81), RGB(103, 146, 174), 2 + shimmer));
    }
}

static void draw_lantern(int x, int y, int size, unsigned phase, unsigned color)
{
    static const uint16_t shades[][3] = {
        {RGB(255, 143, 91), RGB(255, 186, 106), RGB(255, 229, 164)},
        {RGB(218, 48, 69), RGB(245, 89, 84), RGB(255, 173, 120)},
        {RGB(203, 70, 156), RGB(249, 119, 191), RGB(255, 189, 217)},
    };
    const uint16_t glow = shades[color][0], paper = shades[color][1], flame = shades[color][2];
    if (size == 0) {
        light(x, y, paper, 10 + (wave(phase) + 32) / 21);
        light(x, y + 1, glow, 4);
        return;
    }

    const int radius = size + 2;
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const int distance = magnitude(dx) + magnitude(dy);
            if (distance <= radius + 1)
                light(x + dx, y + dy, glow, 3 + radius - distance);
        }
    }
    if (custom_lantern.width) {
        draw_sprite(&custom_lantern, x, y, 2 + size * 3, false);
        return;
    }
    span(pixels, x - size, x + size, y - size, blend(paper, glow, 7));
    for (int dy = -size + 1; dy <= size; ++dy)
        span(pixels, x - size, x + size, y + dy, paper);
    span(pixels, x - size + 1, x + size - 1, y + size, flame);
    put(pixels, x, y, flame);
    put(pixels, x, y + size + 1, glow);
}

static void draw_lanterns(void)
{
    for (unsigned i = 0; i < 28; ++i) {
        const unsigned speed = 3 + i % 4;
        const unsigned route = i < 20 ? 101 : 55;
        const int y = 91 - (int)((clock_tick * speed / 8 + i * 37 + i * i * 3) % route);
        const int x = (int)((i * 47 + i * i * 3 + 9) % 120) + wave(clock_tick / 2 + i * 7) / 10;
        const int size = y > 22 && i % 9 == 0 ? 2 : i % 3 == 0 ? 1 : 0;
        draw_lantern(x, y, size, clock_tick + i * 11, 0);
        if (y >= 64) {
            for (int row = 0; row < 3; ++row) {
                const int offset = wave(clock_tick * 2 + i * 9 + row * 8) / 14;
                const int surface = 93 + (91 - y) / 3 + row * 2;
                const int width = size + (row & 1);
                for (int dx = -width; dx <= width; ++dx) {
                    light(x + offset + dx, surface, RGB(251, 151, 92), 6 - row);
                }
            }
        }
    }

    static const uint16_t reflection[] = {RGB(251, 151, 92), RGB(230, 68, 78), RGB(227, 98, 164)};
    for (unsigned i = 0; i < PLAYER_LANTERNS; ++i) {
        if (!play.lanterns[i].active)
            continue;
        const int age = play.lanterns[i].age;
        const unsigned phase = i * 9;
        const int x = play.lanterns[i].x + (wave(age + phase) - wave(phase)) / 8;
        const int y = (int)play.lanterns[i].y - age * 3 / 5;
        const unsigned color = play.lanterns[i].color;
        draw_lantern(x, y, y > 35 ? 2 : 1, age, color);
        if (age < 72) {
            for (int row = 0; row < 3; ++row) {
                const int surface = 94 + (90 - play.lanterns[i].y) / 4 + row * 2;
                light(x, surface, reflection[color], 7 - age / 12);
                light(x + 1 + row, surface, reflection[color], 7 - age / 12);
            }
        }
    }
}

static void draw_red_flowers(void)
{
    static const uint8_t bases[][2] = {
        {0, 115},   {4, 111},   {7, 118},   {10, 114},  {13, 119},  {16, 116}, {21, 119},
        {26, 117},  {31, 119},  {82, 119},  {88, 117},  {92, 119},  {96, 116}, {100, 118},
        {104, 112}, {108, 116}, {112, 111}, {116, 117}, {119, 112},
    };
    const uint16_t leaf = RGB(24, 53, 56), stem = RGB(15, 36, 44);
    const uint16_t scarlet = RGB(171, 49, 69), petal = RGB(219, 75, 86), wine = RGB(111, 34, 58);
    for (unsigned i = 0; i < sizeof(bases) / sizeof(*bases); ++i) {
        const int root = bases[i][0], ground = bases[i][1];
        const int sway = wave(clock_tick / 3 + i * 9) / 28;
        const int dx = (int)(i % 5) - 2 + sway;
        const int height = 4 + (i * 7) % 10, x = root + dx, y = ground - height;
        const point_t joint = {root + dx / 2, ground - height / 2};
        line(pixels, (point_t){root, ground}, joint, stem);
        line(pixels, joint, (point_t){x, y + 1}, leaf);
        line(pixels, joint, (point_t){joint.x + (i % 2 ? 3 : -3), joint.y - 2}, leaf);
        span(pixels, x - 1, x + 1, y - 1, i % 3 ? scarlet : petal);
        span(pixels, x - 2, x + 2, y, i % 3 ? petal : scarlet);
        put(pixels, x, y + 1, wine);
        put(pixels, x, y, RGB(236, 113, 100));
    }
}

static aquarium_row_t *render_frame(const aquarium_settings_t *settings, bool calibrating, bool show_clouds,
                                    int sky_override, void (*paint_background)(aquarium_row_t *, uint8_t))
{
    memset(pixels, 0, sizeof(framebuffer));
    if (calibrating) {
        draw_calibration();
        return pixels;
    }
    if (paint_background)
        paint_background(pixels, settings->scene);
    if (settings->scene == SCENE_COMMUNITY) {
        const community_options_t options = community_options();
        aquarium_settings_t water = *settings;
        water.plants = options.plants;
        draw_plants(&water);
        community_draw(pixels, options.visible);
        draw_bubbles(&water);
        draw_crab();
        return pixels;
    }
    if (settings->scene == SCENE_CUSTOM)
        return pixels;
    if (settings->scene >= LANDSCAPE_FIRST) {
        landscape_draw(pixels, settings->scene, show_clouds, sky_override);
        return pixels;
    }
    if (settings->scene == SCENE_FIREWORKS) {
        draw_fireworks();
        return pixels;
    }

    if (settings->scene == SCENE_SKY) {
        const uint8_t sky = sky_override < 0 ? settings->sky : sky_override;
        const bool mountains = settings->mountains && (sky == SKY_SUNSET || sky_override >= 0);
        if (sky == SKY_NIGHT)
            draw_night();
        else if (sky == SKY_SUNRISE || sky == SKY_SUNSET)
            draw_sun(sky, mountains);
        if (mountains)
            draw_mountains();
        if (show_clouds)
            draw_clouds(sky, false);
        if (sky == SKY_RAIN) {
            draw_rain(false);
            draw_rain(true);
        }
        if ((sky == SKY_NIGHT || sky_override >= 0) && play.meteor_time)
            draw_meteor();
        draw_birds(sky);
        return pixels;
    }

    if (settings->scene == SCENE_GRASS) {
        draw_prairie(sky_override < 0 ? settings->grass : sky_override, show_clouds, sky_override >= 0);
        return pixels;
    }

    if (settings->scene == SCENE_CITY) {
        static const uint8_t city_times[] = {CITY_SUNRISE, CITY_SUNSET, CITY_NIGHT, CITY_CLEAR};
        draw_city(sky_override < 0 ? settings->city : city_times[sky_override], show_clouds);
        return pixels;
    }

    if (settings->scene == SCENE_LANTERNS) {
        draw_lantern_background();
        draw_lanterns();
        draw_red_flowers();
        return pixels;
    }

    draw_plants(settings);
    for (unsigned depth = 0; depth < 3; ++depth) {
        for (unsigned i = 0; i < settings->fish_count; ++i) {
            if (fish[i].depth != depth || respawn_ticks[i] || hidden_ticks[i])
                continue;
            const unsigned style = i % (custom_count + 1);
            if (style < custom_count)
                draw_custom_fish(&fish[i], &custom[style]);
            else
                draw_fish(&fish[i]);
        }
    }
    draw_bubbles(settings);
    if (play.toy_time) {
        const point_t toy = toy_position();
        ellipse(pixels, toy.x, toy.y, 3, 2, RGB(255, 200, 80));
        ellipse(pixels, toy.x + 2, toy.y - 2, 1, 1, RGB(255, 230, 112));
        put(pixels, toy.x + 3, toy.y - 2, RGB(239, 120, 63));
    }
    if (hunt.bubbles) {
        const int age = 12 - (int)hunt.bubbles;
        bubble(hunt.bite.x - 2, hunt.bite.y - age / 2, 1);
        bubble(hunt.bite.x + 2, hunt.bite.y - 3 - age, 1);
    }
    draw_crab();
    for (unsigned i = 0; i < FOOD_COUNT; ++i) {
        if (!pellets[i].active)
            continue;
        const int x = pellets[i].x / FP, y = pellets[i].y / FP;
        light(x - 1, y, RGB(255, 145, 98), 6);
        put(pixels, x, y, RGB(255, 224, 135));
    }
    return pixels;
}

aquarium_row_t *aquarium_render(const aquarium_settings_t *settings, bool calibrating, uint8_t clouds_hidden,
                                int cycle_ms, void (*paint_background)(aquarium_row_t *frame, uint8_t scene))
{
    const uint8_t scene_bit = aquarium_sky_scene_bit(settings->scene);
    const bool show_clouds = !(clouds_hidden & scene_bit);
    if (calibrating || cycle_ms < 0 || !scene_bit) {
        return render_frame(settings, calibrating, show_clouds, -1, paint_background);
    }
    static const struct {
        unsigned ms;
        uint8_t sky;
    } keys[] = {
        {0, SKY_NIGHT},   {5000, SKY_NIGHT},   {14000, SKY_SUNRISE}, {24000, SKY_DAY},
        {36000, SKY_DAY}, {48000, SKY_SUNSET}, {57000, SKY_NIGHT},   {DAY_CYCLE_MS, SKY_NIGHT},
    };
    const unsigned elapsed = (unsigned)cycle_ms % DAY_CYCLE_MS;
    unsigned next = 1;
    while (elapsed >= keys[next].ms)
        ++next;
    const uint8_t from = keys[next - 1].sky, to = keys[next].sky;
    if (from == to)
        return render_frame(settings, false, show_clouds, from, paint_background);
    const unsigned t = (elapsed - keys[next - 1].ms) * 256 / (keys[next].ms - keys[next - 1].ms);
    const unsigned weight = (t * t * (768 - 2 * t) + 32768) >> 16;
    if (!weight || weight == 256) {
        return render_frame(settings, false, show_clouds, weight ? to : from, paint_background);
    }

    render_frame(settings, false, show_clouds, from, paint_background);
    pixels = cycle_framebuffer;
    render_frame(settings, false, show_clouds, to, paint_background);
    pixels = framebuffer;
    for (unsigned y = 0; y < AQUARIUM_HEIGHT; ++y) {
        for (unsigned x = 0; x < AQUARIUM_WIDTH; ++x) {
            const uint16_t a = framebuffer[y][x], b = cycle_framebuffer[y][x];
            if (a == b)
                continue;
            const unsigned inv = 256 - weight;
            const unsigned r = (((a >> 11) * inv + (b >> 11) * weight + 128) >> 8) << 11;
            const unsigned g = ((((a >> 5) & 63) * inv + ((b >> 5) & 63) * weight + 128) >> 8) << 5;
            const unsigned blue = ((a & 31) * inv + (b & 31) * weight + 128) >> 8;
            framebuffer[y][x] = r | g | blue;
        }
    }
    return framebuffer;
}
